#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <roapi.h>
#include <wrl.h>
#include <wrl/wrappers/corewrappers.h>
#include <windows.media.h>
#include <windows.foundation.h>
#include <windows.storage.streams.h>
#include <SystemMediaTransportControlsInterop.h>
#include <WebView2.h>
#include <jni.h>
#include "playback_policy.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <clocale>
#include <cmath>
#include <condition_variable>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <deque>
#include <functional>
#include <fstream>
#include <locale>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HStringReference;

extern "C" {
typedef struct mpv_handle mpv_handle;

typedef enum mpv_format {
    MPV_FORMAT_NONE = 0,
    MPV_FORMAT_STRING = 1,
    MPV_FORMAT_OSD_STRING = 2,
    MPV_FORMAT_FLAG = 3,
    MPV_FORMAT_INT64 = 4,
    MPV_FORMAT_DOUBLE = 5,
} mpv_format;

typedef enum mpv_event_id {
    MPV_EVENT_NONE = 0,
    MPV_EVENT_SHUTDOWN = 1,
} mpv_event_id;

typedef struct mpv_event {
    mpv_event_id event_id;
    int error;
    uint64_t reply_userdata;
    void *data;
} mpv_event;
}

namespace {

HMODULE gModule = nullptr;
constexpr UINT WM_NUVIO_TASK = WM_APP + 0x4E50;
constexpr UINT WM_NUVIO_SMTC_TASK = WM_APP + 0x4E51;
constexpr UINT WM_NUVIO_SMTC_QUIT = WM_APP + 0x4E52;
constexpr UINT WM_NUVIO_WARMUP_QUIT = WM_APP + 0x4E53;
constexpr UINT_PTR NUVIO_TIMER_ID = 0x4E50;
constexpr UINT_PTR NUVIO_WEBVIEW_RETRY_TIMER_ID = 0x4E51;

// Caps on waiting for the player's own UI thread during teardown. Exceeding these means that
// thread is wedged; shutdown gives up rather than blocking the caller forever.
constexpr UINT kUiTaskTimeoutMs = 2000;
constexpr UINT kShutdownJoinTimeoutMs = 3000;
constexpr double kMaxVolumePercent = 200.0;

const wchar_t *kMessageWindowClass = L"NuvioPlayerBridgeMessageWindow";
const wchar_t *kContainerWindowClass = L"NuvioPlayerBridgeContainerWindow";
const wchar_t *kSmtcWindowClass = L"NuvioPlayerBridgeSmtcWindow";
const wchar_t *kWarmupWindowClass = L"NuvioPlayerBridgeWarmupWindow";
constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
constexpr DWORD kDwmwaUseImmersiveDarkModeLegacy = 19;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaBorderColor = 34;
constexpr DWORD kDwmwaCaptionColor = 35;
constexpr DWORD kDwmwaTextColor = 36;
constexpr DWORD kDwmwcpRound = 2;

struct BorderlessFullscreenState {
    LONG_PTR style = 0;
    LONG_PTR exStyle = 0;
    WINDOWPLACEMENT placement = {};
};

std::mutex gBorderlessFullscreenMutex;
std::unordered_map<HWND, BorderlessFullscreenState> gBorderlessFullscreenStates;

// Remembered so the dark chrome can be restored after leaving borderless fullscreen:
// re-adding WS_CAPTION otherwise flashes a default white title bar.
struct DwmChromeColors {
    bool darkMode = false;
    COLORREF caption = 0;
    COLORREF border = 0;
    COLORREF text = 0;
};

std::mutex gDwmChromeMutex;
std::unordered_map<HWND, DwmChromeColors> gDwmChromeColors;

struct DisplaySleepInhibitRequest {
    std::mutex mutex;
    std::condition_variable condition;
    bool stop = false;
};

std::mutex gDisplaySleepInhibitMutex;
std::shared_ptr<DisplaySleepInhibitRequest> gDisplaySleepInhibitRequest;
std::thread *gDisplaySleepInhibitThread = nullptr;

void displaySleepInhibitThreadMain(std::shared_ptr<DisplaySleepInhibitRequest> request) {
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);

    std::unique_lock<std::mutex> lock(request->mutex);
    request->condition.wait(lock, [request] { return request->stop; });
    lock.unlock();

    SetThreadExecutionState(ES_CONTINUOUS);
}

bool setDisplaySleepInhibited(bool inhibited) {
    if (inhibited) {
        std::lock_guard<std::mutex> stateLock(gDisplaySleepInhibitMutex);
        if (gDisplaySleepInhibitThread != nullptr) return true;

        auto request = std::make_shared<DisplaySleepInhibitRequest>();
        try {
            gDisplaySleepInhibitThread = new std::thread(displaySleepInhibitThreadMain, request);
            gDisplaySleepInhibitRequest = request;
            return true;
        } catch (...) {
            gDisplaySleepInhibitRequest.reset();
            return false;
        }
    }

    std::shared_ptr<DisplaySleepInhibitRequest> request;
    std::thread *threadToJoin = nullptr;
    {
        std::lock_guard<std::mutex> stateLock(gDisplaySleepInhibitMutex);
        if (gDisplaySleepInhibitThread == nullptr) return true;

        request = gDisplaySleepInhibitRequest;
        threadToJoin = gDisplaySleepInhibitThread;
        gDisplaySleepInhibitThread = nullptr;
        gDisplaySleepInhibitRequest.reset();
    }

    if (request) {
        {
            std::lock_guard<std::mutex> requestLock(request->mutex);
            request->stop = true;
        }
        request->condition.notify_all();
    }
    if (threadToJoin != nullptr) {
        if (threadToJoin->joinable()) {
            threadToJoin->join();
        }
        delete threadToJoin;
    }
    return true;
}

std::wstring toWide(const std::string &value) {
    if (value.empty()) return std::wstring();
    int size = MultiByteToWideChar(CP_UTF8, 0, value.data(), (int)value.size(), nullptr, 0);
    if (size <= 0) return std::wstring();
    std::wstring result((size_t)size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), (int)value.size(), result.data(), size);
    return result;
}

std::string toUtf8(const std::wstring &value) {
    if (value.empty()) return std::string();
    int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), (int)value.size(), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return std::string();
    std::string result((size_t)size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), (int)value.size(), result.data(), size, nullptr, nullptr);
    return result;
}

std::string jstringToUtf8(JNIEnv *env, jstring value) {
    if (!value) return std::string();
    jsize length = env->GetStringLength(value);
    const jchar *chars = env->GetStringChars(value, nullptr);
    if (!chars) return std::string();
    std::wstring wide(reinterpret_cast<const wchar_t *>(chars), (size_t)length);
    env->ReleaseStringChars(value, chars);
    return toUtf8(wide);
}

jstring newJavaStringUtf8(JNIEnv *env, const std::string &value) {
    std::wstring wide = toWide(value);
    return env->NewString(reinterpret_cast<const jchar *>(wide.data()), (jsize)wide.size());
}

std::vector<std::string> jstringArrayToVector(JNIEnv *env, jobjectArray values) {
    std::vector<std::string> result;
    if (!values) return result;
    jsize count = env->GetArrayLength(values);
    result.reserve((size_t)count);
    for (jsize index = 0; index < count; index++) {
        jstring item = (jstring)env->GetObjectArrayElement(values, index);
        std::string value = jstringToUtf8(env, item);
        if (!value.empty()) {
            result.push_back(value);
        }
        env->DeleteLocalRef(item);
    }
    return result;
}

void throwJavaError(JNIEnv *env, const std::string &message) {
    jclass exceptionClass = env->FindClass("java/lang/IllegalStateException");
    if (exceptionClass) {
        env->ThrowNew(exceptionClass, message.c_str());
    }
}

std::string trim(const std::string &value) {
    const char *spaces = " \t\r\n";
    size_t start = value.find_first_not_of(spaces);
    if (start == std::string::npos) return std::string();
    size_t end = value.find_last_not_of(spaces);
    return value.substr(start, end - start + 1);
}

std::string lowerCopy(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return (char)std::tolower(ch);
    });
    return value;
}

COLORREF rgbIntToColorRef(jint rgb) {
    BYTE red = (BYTE)((rgb >> 16) & 0xFF);
    BYTE green = (BYTE)((rgb >> 8) & 0xFF);
    BYTE blue = (BYTE)(rgb & 0xFF);
    return RGB(red, green, blue);
}

void setDwmWindowAttribute(HWND hwnd, DWORD attribute, const void *value, DWORD valueSize) {
    (void)DwmSetWindowAttribute(hwnd, attribute, value, valueSize);
}

bool getMonitorRect(HWND hwnd, bool workArea, RECT &rect) {
    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!monitor) return false;

    MONITORINFO monitorInfo = {};
    monitorInfo.cbSize = sizeof(MONITORINFO);
    if (!GetMonitorInfoW(monitor, &monitorInfo)) return false;

    rect = workArea ? monitorInfo.rcWork : monitorInfo.rcMonitor;
    const LONG width = rect.right - rect.left;
    const LONG height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) return false;

    return true;
}

RECT resolveBorderlessFullscreenRect(HWND hwnd, int x, int y, int width, int height) {
    RECT rect = {};
    if (getMonitorRect(hwnd, false, rect)) return rect;

    rect.left = x;
    rect.top = y;
    rect.right = x + std::max(1, width);
    rect.bottom = y + std::max(1, height);
    return rect;
}

void applyDwmWindowChrome(HWND hwnd, bool darkMode, COLORREF captionColor, COLORREF borderColor, COLORREF textColor) {
    if (!hwnd || !IsWindow(hwnd)) return;

    BOOL enabled = darkMode ? TRUE : FALSE;
    HRESULT darkModeResult = DwmSetWindowAttribute(
        hwnd,
        kDwmwaUseImmersiveDarkMode,
        &enabled,
        sizeof(enabled)
    );
    if (FAILED(darkModeResult)) {
        setDwmWindowAttribute(hwnd, kDwmwaUseImmersiveDarkModeLegacy, &enabled, sizeof(enabled));
    }

    setDwmWindowAttribute(hwnd, kDwmwaCaptionColor, &captionColor, sizeof(captionColor));
    setDwmWindowAttribute(hwnd, kDwmwaBorderColor, &borderColor, sizeof(borderColor));
    setDwmWindowAttribute(hwnd, kDwmwaTextColor, &textColor, sizeof(textColor));

    {
        std::lock_guard<std::mutex> lock(gDwmChromeMutex);
        for (auto it = gDwmChromeColors.begin(); it != gDwmChromeColors.end(); ) {
            if (!IsWindow(it->first)) it = gDwmChromeColors.erase(it);
            else ++it;
        }
        gDwmChromeColors[hwnd] = DwmChromeColors{darkMode, captionColor, borderColor, textColor};
    }
}

// Re-apply the previously stored dark chrome for a window (used after leaving fullscreen).
void reapplyDwmWindowChrome(HWND hwnd) {
    DwmChromeColors colors;
    {
        std::lock_guard<std::mutex> lock(gDwmChromeMutex);
        auto it = gDwmChromeColors.find(hwnd);
        if (it == gDwmChromeColors.end()) return;
        colors = it->second;
    }
    applyDwmWindowChrome(hwnd, colors.darkMode, colors.caption, colors.border, colors.text);
}

void setBorderlessFullscreen(HWND hwnd, bool fullscreen, int x, int y, int width, int height) {
    if (!hwnd || !IsWindow(hwnd)) return;

    if (fullscreen) {
        {
            std::lock_guard<std::mutex> lock(gBorderlessFullscreenMutex);
            for (auto it = gBorderlessFullscreenStates.begin(); it != gBorderlessFullscreenStates.end(); ) {
                if (!IsWindow(it->first)) it = gBorderlessFullscreenStates.erase(it);
                else ++it;
            }
            if (gBorderlessFullscreenStates.find(hwnd) == gBorderlessFullscreenStates.end()) {
                BorderlessFullscreenState state;
                state.style = GetWindowLongPtrW(hwnd, GWL_STYLE);
                state.exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
                state.placement.length = sizeof(WINDOWPLACEMENT);
                GetWindowPlacement(hwnd, &state.placement);
                gBorderlessFullscreenStates.emplace(hwnd, state);
            }
        }

        RECT fullscreenRect = resolveBorderlessFullscreenRect(hwnd, x, y, width, height);
        if (IsIconic(hwnd) || IsZoomed(hwnd)) {
            ShowWindow(hwnd, SW_RESTORE);
        }

        // Every step below (frame change, then the inset nudge) would otherwise repaint the window
        // while Compose is still laid out at the old framed size, and those intermediate frames are
        // what shows as a flash on the way into fullscreen. Suppress painting for the whole
        // transition and draw exactly once at the end.
        SendMessageW(hwnd, WM_SETREDRAW, FALSE, 0);

        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        style &= ~(LONG_PTR)(WS_CAPTION | WS_THICKFRAME);
        exStyle &= ~(LONG_PTR)(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);

        SetWindowPos(
            hwnd,
            HWND_TOP,
            fullscreenRect.left,
            fullscreenRect.top,
            fullscreenRect.right - fullscreenRect.left,
            fullscreenRect.bottom - fullscreenRect.top,
            SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_NOREDRAW
        );

        // Removing the caption/frame changes the client insets but NOT the outer window rect when
        // the window was previously maximized (both are the full monitor). AWT only recomputes a
        // top-level window's insets on an actual size change, so without one it keeps laying Compose
        // out at the old, inset (framed) client size, leaving an unpainted strip on the right and
        // bottom (the "white border"). Nudge the size by 1px to force AWT to recompute insets to
        // zero and re-lay-out its children to fill the borderless client.
        const int fsWidth = fullscreenRect.right - fullscreenRect.left;
        const int fsHeight = fullscreenRect.bottom - fullscreenRect.top;
        SetWindowPos(hwnd, nullptr, 0, 0, fsWidth, fsHeight - 1,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_NOREDRAW);
        SetWindowPos(hwnd, nullptr, 0, 0, fsWidth, fsHeight,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_NOREDRAW);

        SendMessageW(hwnd, WM_SETREDRAW, TRUE, 0);
        reapplyDwmWindowChrome(hwnd);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        return;
    }

    BorderlessFullscreenState state;
    bool hasState = false;
    {
        std::lock_guard<std::mutex> lock(gBorderlessFullscreenMutex);
        auto iterator = gBorderlessFullscreenStates.find(hwnd);
        if (iterator != gBorderlessFullscreenStates.end()) {
            state = iterator->second;
            gBorderlessFullscreenStates.erase(iterator);
            hasState = true;
        }
    }
    if (!hasState) return;

    SetWindowLongPtrW(hwnd, GWL_STYLE, state.style);
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, state.exStyle);
    SetWindowPos(
        hwnd,
        nullptr,
        0,
        0,
        0,
        0,
        SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE
    );

    // Re-adding the caption re-exposes a default (white) title bar; restore the dark chrome and
    // force a non-client redraw before the placement change so it never flashes through.
    reapplyDwmWindowChrome(hwnd);
    RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);

    state.placement.length = sizeof(WINDOWPLACEMENT);
    const bool restoreMaximized = state.placement.showCmd == SW_SHOWMAXIMIZED;
    if (restoreMaximized) {
        WINDOWPLACEMENT normalPlacement = state.placement;
        normalPlacement.showCmd = SW_SHOWNORMAL;
        SetWindowPlacement(hwnd, &normalPlacement);
        ShowWindow(hwnd, SW_MAXIMIZE);
        return;
    }

    SetWindowPlacement(hwnd, &state.placement);
}

bool containsCaseInsensitive(const std::string &haystack, const std::string &needle) {
    return lowerCopy(haystack).find(lowerCopy(needle)) != std::string::npos;
}

std::string jsonEscape(const std::string &value) {
    std::string result;
    result.reserve(value.size() + 8);
    for (unsigned char ch : value) {
        switch (ch) {
            case '\\': result += "\\\\"; break;
            case '"': result += "\\\""; break;
            case '\b': result += "\\b"; break;
            case '\f': result += "\\f"; break;
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '\t': result += "\\t"; break;
            default:
                if (ch < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", ch);
                    result += buffer;
                } else {
                    result.push_back((char)ch);
                }
        }
    }
    return result;
}

std::wstring javaScriptStringLiteral(const std::string &value) {
    std::string escaped;
    escaped.reserve(value.size() + 8);
    escaped.push_back('"');
    escaped += jsonEscape(value);
    escaped.push_back('"');
    return toWide(escaped);
}

std::wstring moduleDirectory() {
    wchar_t buffer[MAX_PATH] = {};
    DWORD length = GetModuleFileNameW(gModule, buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return std::wstring();
    std::wstring path(buffer, buffer + length);
    size_t separator = path.find_last_of(L"\\/");
    if (separator == std::wstring::npos) return std::wstring();
    return path.substr(0, separator);
}

std::string hresultMessage(const char *operation, HRESULT hr) {
    std::ostringstream builder;
    builder << operation << " failed: 0x" << std::hex << (unsigned long)hr;
    return builder.str();
}

std::wstring localAppDataDirectory(const wchar_t *name) {
    PWSTR localAppData = nullptr;
    HRESULT result = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData);
    if (FAILED(result) || !localAppData) {
        if (localAppData) CoTaskMemFree(localAppData);
        throw std::runtime_error(hresultMessage("SHGetKnownFolderPath", result));
    }
    std::wstring directory(localAppData);
    CoTaskMemFree(localAppData);
    directory += L"\\NuvioCinema\\";
    directory += name;
    int createResult = SHCreateDirectoryExW(nullptr, directory.c_str(), nullptr);
    if (createResult != ERROR_SUCCESS && createResult != ERROR_ALREADY_EXISTS && createResult != ERROR_FILE_EXISTS) {
        throw std::runtime_error("Failed to create Nuvio local data directory");
    }
    return directory;
}

std::wstring webViewUserDataDirectory() {
    return localAppDataDirectory(L"WebView2");
}

std::string mpvShaderCacheDirectory() {
    try {
        return toUtf8(localAppDataDirectory(L"Cache\\mpv-shaders"));
    } catch (...) {
        return std::string();
    }
}

bool unifiedMemoryGpu() {
    static const bool unified = []() {
        ComPtr<ID3D11Device> device;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr))) {
            return false;
        }
        D3D11_FEATURE_DATA_D3D11_OPTIONS2 options = {};
        return SUCCEEDED(device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &options, sizeof(options))) &&
            options.UnifiedMemoryArchitecture;
    }();
    return unified;
}

struct MpvApi {
    using mpv_create_fn = mpv_handle *(*)();
    using mpv_initialize_fn = int (*)(mpv_handle *);
    using mpv_terminate_destroy_fn = void (*)(mpv_handle *);
    using mpv_set_option_fn = int (*)(mpv_handle *, const char *, mpv_format, void *);
    using mpv_set_option_string_fn = int (*)(mpv_handle *, const char *, const char *);
    using mpv_set_property_fn = int (*)(mpv_handle *, const char *, mpv_format, void *);
    using mpv_set_property_string_fn = int (*)(mpv_handle *, const char *, const char *);
    using mpv_get_property_fn = int (*)(mpv_handle *, const char *, mpv_format, void *);
    using mpv_command_fn = int (*)(mpv_handle *, const char **);
    using mpv_error_string_fn = const char *(*)(int);
    using mpv_free_fn = void (*)(void *);
    using mpv_wait_event_fn = mpv_event *(*)(mpv_handle *, double);
    using mpv_wakeup_fn = void (*)(mpv_handle *);
    using mpv_observe_property_fn = int (*)(mpv_handle *, uint64_t, const char *, mpv_format);

    HMODULE library = nullptr;
    std::once_flag loadOnce;
    std::string loadFailure;

    mpv_create_fn create = nullptr;
    mpv_initialize_fn initialize = nullptr;
    mpv_terminate_destroy_fn terminateDestroy = nullptr;
    mpv_set_option_fn setOption = nullptr;
    mpv_set_option_string_fn setOptionString = nullptr;
    mpv_set_property_fn setProperty = nullptr;
    mpv_set_property_string_fn setPropertyString = nullptr;
    mpv_get_property_fn getProperty = nullptr;
    mpv_command_fn command = nullptr;
    mpv_error_string_fn errorString = nullptr;
    mpv_free_fn freeValue = nullptr;
    mpv_wait_event_fn waitEvent = nullptr;
    mpv_wakeup_fn wakeup = nullptr;
    mpv_observe_property_fn observeProperty = nullptr;

    void ensureLoaded() {
        std::call_once(loadOnce, [this]() { load(); });
        if (!library) {
            throw std::runtime_error(loadFailure.empty() ? "Unable to load libmpv-2.dll." : loadFailure);
        }
    }

    std::string errorText(int error) {
        if (!errorString) return "unknown";
        const char *text = errorString(error);
        return text ? text : "unknown";
    }

    void load() {
        std::vector<std::wstring> candidates;

        wchar_t envPath[32768] = {};
        DWORD envCapacity = (DWORD)(sizeof(envPath) / sizeof(envPath[0]));
        DWORD envLength = GetEnvironmentVariableW(L"NUVIO_LIBMPV_PATH", envPath, envCapacity);
        if (envLength > 0 && envLength < envCapacity) {
            candidates.emplace_back(envPath, envPath + envLength);
        }

        std::wstring moduleDir = moduleDirectory();
        if (!moduleDir.empty()) {
            candidates.push_back(moduleDir + L"\\libmpv-2.dll");
        }
        candidates.push_back(L"libmpv-2.dll");
        candidates.push_back(L"C:\\Program Files (x86)\\Nuvio\\app\\native\\libmpv-2.dll");
        candidates.push_back(L"C:\\msys64\\ucrt64\\bin\\libmpv-2.dll");

        for (const std::wstring &candidate : candidates) {
            if (candidate.find(L'\\') != std::wstring::npos || candidate.find(L'/') != std::wstring::npos) {
                library = LoadLibraryExW(candidate.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            } else {
                library = LoadLibraryW(candidate.c_str());
            }
            if (library) break;
        }

        if (!library) {
            loadFailure = "Unable to load libmpv-2.dll. Bundle it under native/windows or set NUVIO_LIBMPV_PATH.";
            return;
        }

        create = loadSymbol<mpv_create_fn>("mpv_create");
        initialize = loadSymbol<mpv_initialize_fn>("mpv_initialize");
        terminateDestroy = loadSymbol<mpv_terminate_destroy_fn>("mpv_terminate_destroy");
        setOption = loadSymbol<mpv_set_option_fn>("mpv_set_option");
        setOptionString = loadSymbol<mpv_set_option_string_fn>("mpv_set_option_string");
        setProperty = loadSymbol<mpv_set_property_fn>("mpv_set_property");
        setPropertyString = loadSymbol<mpv_set_property_string_fn>("mpv_set_property_string");
        getProperty = loadSymbol<mpv_get_property_fn>("mpv_get_property");
        command = loadSymbol<mpv_command_fn>("mpv_command");
        errorString = loadSymbol<mpv_error_string_fn>("mpv_error_string");
        freeValue = loadSymbol<mpv_free_fn>("mpv_free");
        waitEvent = loadSymbol<mpv_wait_event_fn>("mpv_wait_event");
        wakeup = loadSymbol<mpv_wakeup_fn>("mpv_wakeup");
        observeProperty = loadSymbol<mpv_observe_property_fn>("mpv_observe_property");
    }

    template <typename T>
    T loadSymbol(const char *name) {
        FARPROC symbol = GetProcAddress(library, name);
        if (!symbol) {
            loadFailure = std::string("libmpv-2.dll is missing export ") + name + ".";
            FreeLibrary(library);
            library = nullptr;
            throw std::runtime_error(loadFailure);
        }
        return reinterpret_cast<T>(symbol);
    }
};

MpvApi &mpvApi() {
    static MpvApi api;
    api.ensureLoaded();
    return api;
}

class WindowsMpvWebPlayer;
LRESULT CALLBACK messageWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK containerWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK smtcWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK warmupWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

void registerWindowClasses() {
    static std::once_flag once;
    std::call_once(once, []() {
        WNDCLASSEXW messageClass = {};
        messageClass.cbSize = sizeof(messageClass);
        messageClass.lpfnWndProc = messageWindowProc;
        messageClass.hInstance = gModule;
        messageClass.lpszClassName = kMessageWindowClass;
        RegisterClassExW(&messageClass);

        WNDCLASSEXW containerClass = {};
        containerClass.cbSize = sizeof(containerClass);
        containerClass.style = CS_DBLCLKS;
        containerClass.lpfnWndProc = containerWindowProc;
        containerClass.hInstance = gModule;
        containerClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        containerClass.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        containerClass.lpszClassName = kContainerWindowClass;
        RegisterClassExW(&containerClass);

        WNDCLASSEXW smtcClass = {};
        smtcClass.cbSize = sizeof(smtcClass);
        smtcClass.lpfnWndProc = smtcWindowProc;
        smtcClass.hInstance = gModule;
        smtcClass.lpszClassName = kSmtcWindowClass;
        RegisterClassExW(&smtcClass);

        WNDCLASSEXW warmupClass = {};
        warmupClass.cbSize = sizeof(warmupClass);
        warmupClass.lpfnWndProc = warmupWindowProc;
        warmupClass.hInstance = gModule;
        warmupClass.lpszClassName = kWarmupWindowClass;
        RegisterClassExW(&warmupClass);
    });
}

bool joinOrDetachThread(std::thread &thread, UINT timeoutMs) {
    if (!thread.joinable()) return true;
    auto owned = std::make_shared<std::thread>(std::move(thread));
    auto finished = std::make_shared<std::atomic_bool>(false);
    std::thread waiter([owned, finished]() {
        owned->join();
        finished->store(true);
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!finished->load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (finished->load()) {
        waiter.join();
        return true;
    }
    waiter.detach();
    return false;
}

std::mutex gWebView2WarmupMutex;
std::condition_variable gWebView2WarmupCv;
std::thread gWebView2WarmupThread;
DWORD gWebView2WarmupThreadId = 0;
std::atomic<HWND> gWebView2WarmupHwnd{nullptr};
std::atomic_bool gPlayerEverCreated{false};
std::atomic_bool gWebView2WarmupCancel{false};
std::atomic_int gActiveWebViewCount{0};
std::atomic<DWORD> gLastWebView2BrowserPid{0};
bool gWebView2WarmupStarted = false;
bool gWebView2WarmupReady = false;
bool gWebView2WarmupSucceeded = false;

void recordWebView2BrowserPid(ICoreWebView2 *webView) {
    if (!webView) return;
    UINT32 pid = 0;
    if (SUCCEEDED(webView->get_BrowserProcessId(&pid)) && pid != 0) {
        gLastWebView2BrowserPid.store(static_cast<DWORD>(pid));
    }
}

void waitForPreviousWebView2BrowserExit(DWORD maxWaitMs) {
    if (gActiveWebViewCount.load() > 0) return;
    DWORD prevPid = gLastWebView2BrowserPid.load();
    if (prevPid == 0) return;
    HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, prevPid);
    if (!proc) {
        gLastWebView2BrowserPid.compare_exchange_strong(prevPid, 0);
        return;
    }
    DWORD waitResult = WaitForSingleObject(proc, maxWaitMs);
    CloseHandle(proc);
    if (waitResult == WAIT_OBJECT_0) {
        gLastWebView2BrowserPid.compare_exchange_strong(prevPid, 0);
    }
}

LRESULT CALLBACK warmupWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_NUVIO_WARMUP_QUIT:
            DestroyWindow(hwnd);
            PostQuitMessage(0);
            return 0;
        case WM_NCDESTROY:
            gWebView2WarmupHwnd.store(nullptr);
            return 0;
        default:
            return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

void notifyWebView2WarmupReady(bool succeeded) {
    {
        std::lock_guard<std::mutex> lock(gWebView2WarmupMutex);
        if (!gWebView2WarmupReady) {
            gWebView2WarmupReady = true;
            gWebView2WarmupSucceeded = succeeded;
        }
    }
    gWebView2WarmupCv.notify_all();
}

void runWebView2WarmupThread(std::string controlsUrl) {
    registerWindowClasses();
    MSG queueProbe = {};
    PeekMessageW(&queueProbe, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

    HWND warmupHwnd = CreateWindowExW(
        0,
        kWarmupWindowClass,
        L"",
        0,
        0,
        0,
        0,
        0,
        HWND_MESSAGE,
        nullptr,
        gModule,
        nullptr
    );
    gWebView2WarmupHwnd.store(warmupHwnd);

    {
        std::lock_guard<std::mutex> lock(gWebView2WarmupMutex);
        gWebView2WarmupThreadId = GetCurrentThreadId();
    }
    gWebView2WarmupCv.notify_all();

    struct WarmupState {
        std::string controlsUrl;
        ComPtr<ICoreWebView2Environment> environment;
        ComPtr<ICoreWebView2Controller> controller;
        ComPtr<ICoreWebView2> webView;
        EventRegistrationToken messageToken = {};
        EventRegistrationToken navigationToken = {};
        bool countedActiveWebView = false;
    };
    auto state = std::make_shared<WarmupState>();
    state->controlsUrl = std::move(controlsUrl);

    bool didOleInitialize = false;
    try {
        if (gWebView2WarmupCancel.load()) {
            notifyWebView2WarmupReady(false);
        } else {
            HRESULT oleResult = OleInitialize(nullptr);
            didOleInitialize = SUCCEEDED(oleResult);
            if (FAILED(oleResult)) {
                notifyWebView2WarmupReady(false);
            } else {
                std::wstring userDataDir = webViewUserDataDirectory();
                HRESULT envCallResult = CreateCoreWebView2EnvironmentWithOptions(
                    nullptr,
                    userDataDir.c_str(),
                    nullptr,
                    Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                        [state](HRESULT envResult, ICoreWebView2Environment *createdEnvironment) -> HRESULT {
                            if (gWebView2WarmupCancel.load() || FAILED(envResult) || !createdEnvironment) {
                                notifyWebView2WarmupReady(false);
                                PostQuitMessage(0);
                                return S_OK;
                            }

                            state->environment = createdEnvironment;
                            HRESULT controllerCallResult = createdEnvironment->CreateCoreWebView2Controller(
                                HWND_MESSAGE,
                                Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                                    [state](HRESULT controllerResult, ICoreWebView2Controller *createdController) -> HRESULT {
                                        if (gWebView2WarmupCancel.load() || FAILED(controllerResult) || !createdController) {
                                            notifyWebView2WarmupReady(false);
                                            PostQuitMessage(0);
                                            return S_OK;
                                        }

                                        state->controller = createdController;
                                        state->controller->put_IsVisible(FALSE);
                                        createdController->get_CoreWebView2(&state->webView);
                                        if (!state->webView) {
                                            notifyWebView2WarmupReady(false);
                                            PostQuitMessage(0);
                                            return S_OK;
                                        }
                                        recordWebView2BrowserPid(state->webView.Get());
                                        if (!state->countedActiveWebView) {
                                            state->countedActiveWebView = true;
                                            gActiveWebViewCount.fetch_add(1);
                                        }

                                        state->webView->add_WebMessageReceived(
                                            Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                                [](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args) -> HRESULT {
                                                    if (!args) return S_OK;
                                                    PWSTR messageJson = nullptr;
                                                    if (SUCCEEDED(args->get_WebMessageAsJson(&messageJson)) && messageJson) {
                                                        std::wstring message(messageJson);
                                                        CoTaskMemFree(messageJson);
                                                        if (message.find(L"controlsReady") != std::wstring::npos) {
                                                            notifyWebView2WarmupReady(true);
                                                        }
                                                    }
                                                    return S_OK;
                                                }
                                            ).Get(),
                                            &state->messageToken
                                        );

                                        state->webView->add_NavigationCompleted(
                                            Callback<ICoreWebView2NavigationCompletedEventHandler>(
                                                [](ICoreWebView2 *, ICoreWebView2NavigationCompletedEventArgs *args) -> HRESULT {
                                                    BOOL navigationSucceeded = FALSE;
                                                    if (args) {
                                                        args->get_IsSuccess(&navigationSucceeded);
                                                    }
                                                    notifyWebView2WarmupReady(navigationSucceeded == TRUE);
                                                    return S_OK;
                                                }
                                            ).Get(),
                                            &state->navigationToken
                                        );

                                        std::wstring url = toWide(state->controlsUrl);
                                        HRESULT navigateResult = state->webView->Navigate(url.c_str());
                                        if (FAILED(navigateResult)) {
                                            notifyWebView2WarmupReady(false);
                                            PostQuitMessage(0);
                                        }
                                        return S_OK;
                                    }
                                ).Get()
                            );
                            if (FAILED(controllerCallResult)) {
                                notifyWebView2WarmupReady(false);
                                PostQuitMessage(0);
                            }
                            return S_OK;
                        }
                    ).Get()
                );
                if (FAILED(envCallResult)) {
                    notifyWebView2WarmupReady(false);
                } else {
                    MSG msg = {};
                    while (!gWebView2WarmupCancel.load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                }
            }
        }
    } catch (...) {
        notifyWebView2WarmupReady(false);
    }

    if (state->webView && state->messageToken.value != 0) {
        state->webView->remove_WebMessageReceived(state->messageToken);
    }
    if (state->webView && state->navigationToken.value != 0) {
        state->webView->remove_NavigationCompleted(state->navigationToken);
    }
    if (state->controller) {
        state->controller->Close();
        state->controller.Reset();
    }
    state->webView.Reset();
    state->environment.Reset();
    if (state->countedActiveWebView) {
        state->countedActiveWebView = false;
        gActiveWebViewCount.fetch_sub(1);
    }
    if (warmupHwnd && IsWindow(warmupHwnd)) {
        DestroyWindow(warmupHwnd);
    }
    gWebView2WarmupHwnd.store(nullptr);
    if (didOleInitialize) {
        OleUninitialize();
    }
}

bool startWebView2Warmup(const std::string &controlsUrl) {
    if (gPlayerEverCreated.load()) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(gWebView2WarmupMutex);
        if (gPlayerEverCreated.load()) {
            return false;
        }
        if (!gWebView2WarmupStarted) {
            gWebView2WarmupCancel.store(false);
            gWebView2WarmupStarted = true;
            gWebView2WarmupReady = false;
            gWebView2WarmupSucceeded = false;
            gWebView2WarmupThread = std::thread(runWebView2WarmupThread, controlsUrl);
        }
    }

    std::unique_lock<std::mutex> waitLock(gWebView2WarmupMutex);
    bool completed = gWebView2WarmupCv.wait_for(
        waitLock,
        std::chrono::seconds(5),
        []() { return gWebView2WarmupReady || gWebView2WarmupCancel.load(); }
    );
    if (!completed || gWebView2WarmupCancel.load()) return false;
    return gWebView2WarmupSucceeded;
}

void stopWebView2Warmup() {
    gWebView2WarmupCancel.store(true);
    std::thread threadToJoin;
    DWORD threadId = 0;
    {
        std::unique_lock<std::mutex> lock(gWebView2WarmupMutex);
        if (!gWebView2WarmupStarted) return;
        gWebView2WarmupCv.wait_for(
            lock,
            std::chrono::seconds(1),
            []() { return gWebView2WarmupThreadId != 0 || gWebView2WarmupHwnd.load() != nullptr; }
        );
        threadId = gWebView2WarmupThreadId;
    }

    HWND warmupWindow = gWebView2WarmupHwnd.load();
    if (warmupWindow && IsWindow(warmupWindow)) {
        PostMessageW(warmupWindow, WM_NUVIO_WARMUP_QUIT, 0, 0);
    } else if (threadId != 0) {
        PostThreadMessageW(threadId, WM_QUIT, 0, 0);
    }

    {
        std::lock_guard<std::mutex> lock(gWebView2WarmupMutex);
        if (gWebView2WarmupThread.joinable()) {
            threadToJoin = std::move(gWebView2WarmupThread);
        }
    }
    if (threadToJoin.joinable()) {
        joinOrDetachThread(threadToJoin, kShutdownJoinTimeoutMs);
    }

    {
        std::lock_guard<std::mutex> lock(gWebView2WarmupMutex);
        gWebView2WarmupStarted = false;
        gWebView2WarmupReady = false;
        gWebView2WarmupSucceeded = false;
        gWebView2WarmupThreadId = 0;
    }
    gWebView2WarmupHwnd.store(nullptr);
    gWebView2WarmupCv.notify_all();
}

class WindowsMpvWebPlayer : public std::enable_shared_from_this<WindowsMpvWebPlayer> {
    struct InitializationState {
        std::mutex mutex;
        std::condition_variable cv;
        bool complete = false;
        std::string failure;
    };

public:
    ~WindowsMpvWebPlayer() {
        if (eventSink && javaVm) {
            bool didAttach = false;
            JNIEnv *env = jniEnvDidAttach(&didAttach);
            if (env) {
                env->DeleteGlobalRef(eventSink);
            }
            if (didAttach) {
                javaVm->DetachCurrentThread();
            }
            eventSink = nullptr;
        }
    }

    void initialize(
        HWND host,
        const std::string &sourceUrl,
        const std::vector<std::string> &headerLines,
        bool playWhenReady,
        long long initialPositionMs,
        const std::string &controlsUrl,
        JavaVM *vm,
        int decoderPriority,
        bool nvidiaRtxSuperResolutionEnabled,
        jobject sink,
        jmethodID method
    ) {
        javaVm = vm;
        eventSink = sink;
        eventMethod = method;
        if (!host || !IsWindow(host)) {
            throw std::runtime_error("Unable to resolve the AWT host HWND for native playback.");
        }

        hostHwnd = host;
        gPlayerEverCreated.store(true);
        stopWebView2Warmup();
        waitForPreviousWebView2BrowserExit(2500);

        auto initState = std::make_shared<InitializationState>();
        auto self = shared_from_this();
        uiThread = std::thread(
            [self, controlsUrl, initState]() {
                self->runNativeUiThread(controlsUrl, initState);
            }
        );

        std::unique_lock<std::mutex> lock(initState->mutex);
        const bool initialized = initState->cv.wait_for(
            lock,
            std::chrono::seconds(10),
            [&]() { return initState->complete; }
        );
        if (!initialized) {
            lock.unlock();
            shutdown();
            throw std::runtime_error("Timed out waiting for Windows native player UI thread initialization.");
        }
        if (!initState->failure.empty()) {
            lock.unlock();
            if (uiThread.joinable()) {
                uiThread.join();
            }
            throw std::runtime_error(initState->failure);
        }
        lock.unlock();

        // Start mpv on the create worker (off both AWT EDT and the native UI STA pump) once
        // containerHwnd exists and uiThread is already pumping GetMessageW.
        startMpv(
            sourceUrl,
            headerLines,
            playWhenReady,
            initialPositionMs,
            decoderPriority,
            nvidiaRtxSuperResolutionEnabled
        );

        // Start SMTC on its own dedicated STA thread + hidden top-level WS_POPUP window so
        // ISystemMediaTransportControlsInterop::GetForWindow never touches AWT/WebView2 HWNDs.
        smtcStopping.store(false);
        smtcThread = std::thread([self]() {
            self->runSmtcThread();
        });
    }

    // Waits a bounded time for a thread to finish, then gives up and detaches it. Shutdown must
    // always complete: a thread that never returns must not strand the player's windows alive.
    static bool joinOrDetach(std::thread &thread) {
        return joinOrDetachThread(thread, kShutdownJoinTimeoutMs);
    }

    void shutdown() {
        if (shuttingDown.exchange(true)) {
            return;
        }

        // Hide the player's window immediately, asynchronously, before anything below can block.
        // If the UI thread has stopped pumping, the steps after this can stall and the window is
        // then never destroyed, leaving a zombie child sitting over the AWT host that swallows
        // every mouse and key event while video keeps playing. SWP_ASYNCWINDOWPOS posts rather
        // than sends, so it cannot block on the stalled thread.
        if (containerHwnd && IsWindow(containerHwnd)) {
            SetWindowPos(
                containerHwnd, nullptr, 0, 0, 0, 0,
                SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS
            );
        }

        if (messageHwnd) {
            auto weakSelf = weak_from_this();
            sendUiTask([weakSelf]() {
                if (auto self = weakSelf.lock()) {
                    self->cleanupUiResources();
                    if (GetCurrentThreadId() == self->uiThreadId) {
                        PostQuitMessage(0);
                    }
                }
            }, /*allowDuringShutdown=*/true);
        }

        smtcStopping.store(true);
        HWND smtcTarget = smtcHwnd.load();
        if (smtcTarget) {
            PostMessageW(smtcTarget, WM_NUVIO_SMTC_QUIT, 0, 0);
        }

        stopping.store(true);
        {
            std::unique_lock<std::mutex> lock(mpvMutex, std::try_to_lock);
            if (lock.owns_lock() && mpv && mpvApi().wakeup) {
                mpvApi().wakeup(mpv);
            }
        }
        // Bounded: if a thread will not finish we detach rather than block dispose forever.
        const bool eventJoined = joinOrDetach(eventThread);
        {
            std::lock_guard<std::mutex> lock(mpvTaskMutex);
            if (eventJoined) {
                mpvTasks.clear();
            }
        }
        {
            std::lock_guard<std::mutex> lock(mpvMutex);
            if (mpv && eventJoined) {
                mpvApi().terminateDestroy(mpv);
            }
            mpv = nullptr;
        }
        const bool smtcJoined = joinOrDetach(smtcThread);
        if (smtcJoined) {
            std::lock_guard<std::mutex> lock(smtcTaskMutex);
            smtcTasks.clear();
        }
        bool uiJoined = true;
        if (GetCurrentThreadId() != uiThreadId) {
            uiJoined = joinOrDetach(uiThread);
        }

        if (eventSink && uiJoined) {
            bool didAttach = false;
            JNIEnv *env = jniEnvDidAttach(&didAttach);
            if (env) {
                env->DeleteGlobalRef(eventSink);
            }
            if (didAttach) {
                javaVm->DetachCurrentThread();
            }
            eventSink = nullptr;
        }
        if (uiJoined) {
            {
                std::lock_guard<std::mutex> lock(uiTaskMutex);
                uiTasks.clear();
            }
            eventMethod = nullptr;
            javaVm = nullptr;
        }
    }

    void processUiTasks() {
        std::deque<std::function<void()>> tasks;
        {
            std::lock_guard<std::mutex> lock(uiTaskMutex);
            tasks.swap(uiTasks);
        }
        for (auto &task : tasks) {
            task();
        }
    }

    void onTimer() {
        if (shuttingDown.load()) return;
        layoutNativeSubviews(/*force=*/false);
        if (!controlsWebReady.load() && webViewStarting) {
            const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - webViewAttemptStartedAt
            ).count();
            if (elapsedMs >= 6000) {
                scheduleWebViewRetry("WatchdogTimeout", E_FAIL);
            }
        }
        syncControls();
    }

    void onWebViewRetryTimer() {
        if (messageHwnd) {
            KillTimer(messageHwnd, NUVIO_WEBVIEW_RETRY_TIMER_ID);
        }
        if (!shuttingDown.load() && !controlsWebReady.load() && !activeControlsUrl.empty()) {
            startWebView(activeControlsUrl);
        }
    }

    void updateControlsJson(const std::string &controlsJson) {
        if (controlsJson.empty()) return;
        {
            std::lock_guard<std::mutex> lock(controlsMutex);
            pendingControlsJson = controlsJson;
        }
        auto weakSelf = weak_from_this();
        postUiTask([weakSelf]() {
            if (auto self = weakSelf.lock()) {
                self->flushPendingControlsJsonIfReady();
            }
        });
    }

    void requestFocus() {
        auto weakSelf = weak_from_this();
        postUiTask([weakSelf]() {
            if (auto self = weakSelf.lock()) {
                self->focusNativeControls();
            }
        });
    }

    void beginWindowDrag() {
        if (!containerHwnd) return;
        HWND rootWindow = GetAncestor(containerHwnd, GA_ROOT);
        if (!rootWindow || !IsWindow(rootWindow)) return;
        ReleaseCapture();
        POINT pt;
        GetCursorPos(&pt);
        PostMessageW(rootWindow, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(pt.x, pt.y));
    }

    void beginWindowResize(int hitTest) {
        if (!containerHwnd) return;
        HWND rootWindow = GetAncestor(containerHwnd, GA_ROOT);
        if (!rootWindow || !IsWindow(rootWindow)) return;
        ReleaseCapture();
        POINT pt;
        GetCursorPos(&pt);
        PostMessageW(rootWindow, WM_NCLBUTTONDOWN, hitTest, MAKELPARAM(pt.x, pt.y));
    }

    void notifyNativeResizeStarted() {
        auto weakSelf = weak_from_this();
        postUiTask([weakSelf]() {
            auto self = weakSelf.lock();
            if (!self || self->shuttingDown.load() || !self->webView) return;
            self->webView->ExecuteScript(
                L"window.nuvioNativeViewportChanged ? window.nuvioNativeViewportChanged() : document.getElementById('playerRoot')?.classList.add('native-resizing');",
                nullptr
            );
        });
    }

    void notifyNativeResizeEnded() {
        auto weakSelf = weak_from_this();
        postUiTask([weakSelf]() {
            auto self = weakSelf.lock();
            if (!self || self->shuttingDown.load() || !self->webView) return;
            self->webView->ExecuteScript(
                L"window.nuvioNativeResizeEnded ? window.nuvioNativeResizeEnded() : document.getElementById('playerRoot')?.classList.remove('native-resizing');",
                nullptr
            );
        });
    }

    void syncNativeBounds(int width, int height) {
        if (shuttingDown.load() || width <= 0 || height <= 0) return;
        if (hostHwnd && IsWindow(hostHwnd)) {
            SetWindowPos(hostHwnd, nullptr, 0, 0, width, height,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS | SWP_ASYNCWINDOWPOS);
        }
        if (containerHwnd && IsWindow(containerHwnd)) {
            SetWindowPos(containerHwnd, nullptr, 0, 0, width, height,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS | SWP_ASYNCWINDOWPOS);
        }
        layoutNativeSubviewsAsync();
    }

    void layoutNativeSubviewsAsync() {
        if (layoutSubviewsPending.exchange(true)) {
            return;
        }
        auto weakSelf = weak_from_this();
        postUiTask([weakSelf]() {
            auto self = weakSelf.lock();
            if (!self) return;
            self->layoutSubviewsPending.store(false);
            if (self->shuttingDown.load()) return;
            self->layoutNativeSubviews(/*force=*/true);
        });
    }

    void reparentSurface(HWND newHost) {
        if (!newHost || !IsWindow(newHost)) return;
        auto weakSelf = weak_from_this();
        sendUiTask([weakSelf, newHost]() {
            auto self = weakSelf.lock();
            if (!self || self->shuttingDown.load() || !IsWindow(newHost) || !self->containerHwnd) return;
            self->hostHwnd = newHost;
            LONG_PTR hostStyle = GetWindowLongPtrW(newHost, GWL_STYLE);
            hostStyle |= WS_CLIPCHILDREN;
            SetWindowLongPtrW(newHost, GWL_STYLE, hostStyle);
            SetParent(self->containerHwnd, newHost);
            LONG_PTR style = GetWindowLongPtrW(self->containerHwnd, GWL_STYLE);
            style |= WS_CHILD;
            style &= ~WS_POPUP;
            SetWindowLongPtrW(self->containerHwnd, GWL_STYLE, style);
            self->layoutNativeSubviews(/*force=*/true);
            SetWindowPos(
                self->containerHwnd, nullptr, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS
            );
            self->requestFocus();
        });
    }

    void enqueueMpvTask(std::function<void()> task) {
        if (shuttingDown.load() || stopping.load()) return;
        {
            std::lock_guard<std::mutex> lock(mpvTaskMutex);
            if (shuttingDown.load() || stopping.load()) return;
            if (mpvTasks.size() >= 128) mpvTasks.pop_front();
            mpvTasks.push_back(std::move(task));
        }
        wakeupMpv();
    }

    void runMpvTasks() {
        std::deque<std::function<void()>> tasks;
        {
            std::lock_guard<std::mutex> lock(mpvTaskMutex);
            tasks.swap(mpvTasks);
        }
        for (auto &task : tasks) {
            if (stopping.load() || shuttingDown.load()) break;
            task();
        }
    }

    bool hasPendingMpvWork() {
        {
            std::lock_guard<std::mutex> lock(mpvTaskMutex);
            if (!mpvTasks.empty()) return true;
        }
        {
            std::lock_guard<std::mutex> lock(secondaryCommandMutex);
            if (!secondaryCommands.empty()) return true;
        }
        {
            std::lock_guard<std::mutex> lock(avCommandMutex);
            if (!avCommands.empty()) return true;
        }
        return controlsSampleRequested.load() && !controlsSamplePending.load();
    }

    void refreshTrackCachesLocked() {
        if (!mpv) return;
        std::string audio = tracksJsonForTypeLocked("audio");
        std::string sub = tracksJsonForTypeLocked("sub");
        std::lock_guard<std::mutex> cacheLock(trackCacheMutex);
        cachedAudioTracksJson = std::move(audio);
        cachedSubtitleTracksJson = std::move(sub);
    }

    void setPaused(bool paused) {
        cachedPaused.store(paused);
        postSmtcPlaybackStatus(paused);
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, paused]() {
            auto self = weakSelf.lock();
            if (!self) return;
            {
                std::lock_guard<std::mutex> lock(self->mpvMutex);
                if (!self->mpv) return;
                int flag = paused ? 1 : 0;
                mpvApi().setProperty(self->mpv, "pause", MPV_FORMAT_FLAG, &flag);
            }
            self->controlsSampleRequested.store(true);
        });
    }

    bool isPaused() {
        std::unique_lock<std::mutex> lock(mpvMutex, std::try_to_lock);
        if (lock.owns_lock() && mpv) {
            const bool val = flagPropertyLocked("pause", true);
            cachedPaused.store(val);
            return val;
        }
        return cachedPaused.load();
    }

    void seekToMilliseconds(long long positionMs) {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, positionMs]() {
            auto self = weakSelf.lock();
            if (!self) return;
            {
                std::lock_guard<std::mutex> lock(self->mpvMutex);
                if (!self->mpv) return;
                std::string seconds = std::to_string((double)positionMs / 1000.0);
                const char *cmd[] = {"seek", seconds.c_str(), "absolute+keyframes", nullptr};
                mpvApi().command(self->mpv, cmd);
            }
            self->controlsSampleRequested.store(true);
        });
    }

    void seekByMilliseconds(long long offsetMs) {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, offsetMs]() {
            auto self = weakSelf.lock();
            if (!self) return;
            {
                std::lock_guard<std::mutex> lock(self->mpvMutex);
                if (!self->mpv) return;
                std::string seconds = std::to_string((double)offsetMs / 1000.0);
                const char *cmd[] = {"seek", seconds.c_str(), "relative+keyframes", nullptr};
                mpvApi().command(self->mpv, cmd);
            }
            self->controlsSampleRequested.store(true);
        });
    }

    void setSpeed(double speed) {
        double clamped = std::max(0.25, std::min(4.0, speed));
        cachedSpeed.store(clamped);
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, clamped]() {
            auto self = weakSelf.lock();
            if (!self) return;
            std::lock_guard<std::mutex> lock(self->mpvMutex);
            if (!self->mpv) return;
            double value = clamped;
            mpvApi().setProperty(self->mpv, "speed", MPV_FORMAT_DOUBLE, &value);
        });
    }

    double speed() {
        std::unique_lock<std::mutex> lock(mpvMutex, std::try_to_lock);
        if (lock.owns_lock() && mpv) {
            const double val = doublePropertyLocked("speed", 1.0);
            cachedSpeed.store(val);
            return val;
        }
        return cachedSpeed.load();
    }

    void adjustVolume(double delta) {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, delta]() {
            auto self = weakSelf.lock();
            if (!self) return;
            {
                std::lock_guard<std::mutex> lock(self->mpvMutex);
                if (!self->mpv) return;
                double current = 100.0;
                mpvApi().getProperty(self->mpv, "volume", MPV_FORMAT_DOUBLE, &current);
                double next = std::max(0.0, std::min(kMaxVolumePercent, current + delta));
                mpvApi().setProperty(self->mpv, "volume", MPV_FORMAT_DOUBLE, &next);
                self->cachedVolume.store(next / 100.0);
            }
            self->controlsSampleRequested.store(true);
        });
    }

    void setVolume(double level) {
        double clampedPercent = std::max(0.0, std::min(kMaxVolumePercent, level * 100.0));
        cachedVolume.store(clampedPercent / 100.0);
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, clampedPercent]() {
            auto self = weakSelf.lock();
            if (!self) return;
            {
                std::lock_guard<std::mutex> lock(self->mpvMutex);
                if (!self->mpv) return;
                double next = clampedPercent;
                mpvApi().setProperty(self->mpv, "volume", MPV_FORMAT_DOUBLE, &next);
            }
            self->controlsSampleRequested.store(true);
        });
    }

    double volume() {
        std::unique_lock<std::mutex> lock(mpvMutex, std::try_to_lock);
        if (lock.owns_lock() && mpv) {
            const double val = std::max(0.0, std::min(kMaxVolumePercent, doublePropertyLocked("volume", 100.0))) / 100.0;
            cachedVolume.store(val);
            return val;
        }
        return cachedVolume.load();
    }

    void setResizeMode(int mode) {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, mode]() {
            auto self = weakSelf.lock();
            if (!self) return;
            switch (mode) {
                case 1:
                case 2:
                    self->setStringProperty("keepaspect", "yes");
                    self->setStringProperty("panscan", "1.0");
                    self->setStringProperty("video-unscaled", "no");
                    break;
                case 3:
                    self->setStringProperty("keepaspect", "no");
                    self->setStringProperty("panscan", "0.0");
                    self->setStringProperty("video-unscaled", "no");
                    break;
                default:
                    self->setStringProperty("keepaspect", "yes");
                    self->setStringProperty("panscan", "0.0");
                    self->setStringProperty("video-unscaled", "no");
                    break;
            }
        });
    }

    static double finiteOr(double value, double fallback) {
        return std::isfinite(value) ? value : fallback;
    }

    long long durationMs() {
        return (long long)std::llround(std::max(finiteOr(doubleProperty("duration", 0.0), 0.0), 0.0) * 1000.0);
    }

    long long positionMs() {
        return (long long)std::llround(std::max(finiteOr(doubleProperty("time-pos", 0.0), 0.0), 0.0) * 1000.0);
    }

    long long bufferedPositionMs() {
        double buffered = rawPositionSeconds() + cacheAheadSeconds();
        return (long long)std::llround(std::max(finiteOr(buffered, 0.0), 0.0) * 1000.0);
    }

    bool isLoading() {
        bool paused = isPaused();
        bool eofReached = isEnded();
        bool idle = flagProperty("core-idle", true);
        bool bufferingCache = flagProperty("paused-for-cache", false);
        bool fileReady = doubleProperty("duration", 0.0) > 0.0 || int64Property("track-list/count", 0) > 0;
        return !fileReady || (idle && !paused && !eofReached) || bufferingCache;
    }

    bool isEnded() {
        std::unique_lock<std::mutex> lock(mpvMutex, std::try_to_lock);
        if (lock.owns_lock() && mpv) {
            const bool val = flagPropertyLocked("eof-reached", false);
            cachedEnded.store(val);
            return val;
        }
        return cachedEnded.load();
    }

    std::string mpvStringProperty(const char *name) {
        return stringProperty(name, "");
    }

    std::string audioTracksJson() {
        std::lock_guard<std::mutex> lock(trackCacheMutex);
        return cachedAudioTracksJson;
    }

    std::string subtitleTracksJson() {
        std::lock_guard<std::mutex> lock(trackCacheMutex);
        return cachedSubtitleTracksJson;
    }

    void selectAudioTrackId(int trackId) {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, trackId]() {
            auto self = weakSelf.lock();
            if (!self) return;
            {
                std::lock_guard<std::mutex> lock(self->mpvMutex);
                if (!self->mpv) return;
                int64_t id = trackId;
                mpvApi().setProperty(self->mpv, "aid", MPV_FORMAT_INT64, &id);
                self->refreshTrackCachesLocked();
            }
            self->controlsSampleRequested.store(true);
        });
    }

    void setAudioLanguages(const std::string &languages) {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, languages]() {
            auto self = weakSelf.lock();
            if (!self) return;
            {
                std::lock_guard<std::mutex> lock(self->mpvMutex);
                if (!self->mpv) return;
                mpvApi().setPropertyString(self->mpv, "alang", languages.c_str());
                mpvApi().setPropertyString(self->mpv, "aid", "auto");
                self->refreshTrackCachesLocked();
            }
            self->controlsSampleRequested.store(true);
        });
    }

    std::string playbackSnapshotJson() {
        bool paused = true;
        bool eofReached = false;
        bool loading = true;
        long long durMs = 0;
        long long posMs = 0;
        long long bufMs = 0;
        double currentSpeed = 1.0;
        long long videoW = 0;
        long long videoH = 0;
        long long outDrops = -1;
        long long decDrops = -1;
        std::string hwdec;
        {
            std::lock_guard<std::mutex> lock(mpvMutex);
            if (mpv) {
                paused = flagPropertyLocked("pause", true);
                eofReached = flagPropertyLocked("eof-reached", false);
                const bool idle = flagPropertyLocked("core-idle", true);
                const bool bufferingCache = flagPropertyLocked("paused-for-cache", false);
                const double durSec = finiteOr(doublePropertyLocked("duration", 0.0), 0.0);
                const long long trackCount = int64PropertyLocked("track-list/count", 0);
                const bool fileReady = durSec > 0.0 || trackCount > 0;
                loading = !fileReady || (idle && !paused && !eofReached) || bufferingCache;

                const double posSec = std::max(finiteOr(doublePropertyLocked("time-pos", 0.0), 0.0), 0.0);
                const double effectivePos =
                    (initialStartSeconds > 0.0 && posSec + 5.0 < initialStartSeconds) ? initialStartSeconds : posSec;
                const double cacheTime = finiteOr(doublePropertyLocked("demuxer-cache-time", 0.0), 0.0);
                double aheadSec = 0.0;
                if (cacheTime > 0.0) {
                    aheadSec = cacheTime >= effectivePos - 5.0
                        ? std::max(cacheTime - effectivePos, 0.0)
                        : std::max(cacheTime - posSec, 0.0);
                } else {
                    const double cacheDuration = finiteOr(doublePropertyLocked("demuxer-cache-duration", 0.0), 0.0);
                    if (cacheDuration > 0.0) {
                        aheadSec = cacheDuration;
                    }
                }
                durMs = (long long)std::llround(std::max(durSec, 0.0) * 1000.0);
                posMs = (long long)std::llround(posSec * 1000.0);
                bufMs = (long long)std::llround(std::max(posSec + aheadSec, 0.0) * 1000.0);
                currentSpeed = finiteOr(doublePropertyLocked("speed", 1.0), 1.0);
                videoW = int64PropertyLocked("width", 0);
                videoH = int64PropertyLocked("height", 0);
                outDrops = int64PropertyLocked("frame-drop-count", -1);
                decDrops = int64PropertyLocked("decoder-frame-drop-count", -1);
                hwdec = stringPropertyLocked("hwdec-current", "");
            }
        }
        cachedPaused.store(paused);
        cachedEnded.store(eofReached);
        cachedSpeed.store(currentSpeed);
        const bool playing = !paused && !loading && !eofReached;

        std::ostringstream json;
        json.imbue(std::locale::classic());
        json << "{\"loading\":" << (loading ? "true" : "false")
             << ",\"playing\":" << (playing ? "true" : "false")
             << ",\"ended\":" << (eofReached ? "true" : "false")
             << ",\"durationMs\":" << durMs
             << ",\"positionMs\":" << posMs
             << ",\"bufferedPositionMs\":" << bufMs
             << ",\"speed\":" << currentSpeed
             << ",\"width\":" << videoW
             << ",\"height\":" << videoH
             << ",\"droppedFrames\":";
        if (outDrops >= 0) json << outDrops; else json << "null";
        json << ",\"decoderDroppedFrames\":";
        if (decDrops >= 0) json << decDrops; else json << "null";
        json << ",\"hardwareDecoder\":\"" << jsonEscape(hwdec) << "\"}";
        return json.str();
    }

    void selectSubtitleTrackId(int trackId) {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, trackId]() {
            auto self = weakSelf.lock();
            if (!self) return;
            {
                std::lock_guard<std::mutex> lock(self->mpvMutex);
                if (!self->mpv) return;
                if (trackId < 0) {
                    mpvApi().setPropertyString(self->mpv, "sid", "no");
                } else {
                    int64_t id = trackId;
                    mpvApi().setProperty(self->mpv, "sid", MPV_FORMAT_INT64, &id);
                }
                self->refreshTrackCachesLocked();
            }
            self->controlsSampleRequested.store(true);
        });
    }

    // These commands run on the existing MPV worker, never the WebView/UI thread.
    struct SecondaryCommand { std::string action; std::string payload; double value; };
    std::mutex secondaryCommandMutex;
    std::deque<SecondaryCommand> secondaryCommands;
    std::mutex secondaryExternalMutex;
    std::unordered_set<long long> secondaryExternalTrackIds;
    std::string secondaryExternalLabel;
    std::string secondaryError;
    std::string secondaryPreferences;

    void wakeupMpv() {
        std::unique_lock<std::mutex> lock(mpvMutex, std::try_to_lock);
        if (lock.owns_lock() && mpv && mpvApi().wakeup) {
            mpvApi().wakeup(mpv);
        }
    }

    static std::string extractFilenameLabel(const std::string &path) {
        std::string clean = path;
        size_t q = clean.find_first_of("?#");
        if (q != std::string::npos) clean = clean.substr(0, q);
        size_t sep = clean.find_last_of("/\\");
        std::string base = (sep == std::string::npos) ? clean : clean.substr(sep + 1);
        return base.empty() ? std::string("External subtitle") : base;
    }

    void clearSecondaryExternalTracks() {
        std::vector<long long> toRemove;
        {
            std::lock_guard<std::mutex> lock(secondaryExternalMutex);
            if (secondaryExternalTrackIds.empty() && secondaryExternalLabel.empty()) return;
            toRemove.assign(secondaryExternalTrackIds.begin(), secondaryExternalTrackIds.end());
            secondaryExternalTrackIds.clear();
            secondaryExternalLabel.clear();
        }
        for (long long id : toRemove) {
            command({"sub-remove", std::to_string(id)});
        }
    }

    void enqueueSecondary(const std::string &action, const std::string &payload, double value) {
        {
            std::lock_guard<std::mutex> lock(secondaryCommandMutex);
            if (shuttingDown.load() || payload.size() > 16384 || !std::isfinite(value)) return;
            // Coalesce rapid edits rather than accumulating work during a slow media read.
            secondaryCommands.erase(std::remove_if(secondaryCommands.begin(), secondaryCommands.end(),
                [&](const SecondaryCommand &item) { return item.action == action; }), secondaryCommands.end());
            if (secondaryCommands.size() >= 16) secondaryCommands.pop_front();
            secondaryCommands.push_back({action, payload, value});
        }
        wakeupMpv();
    }

    bool isTextSubtitleId(long long id) {
        long long count = int64Property("track-list/count", 0);
        for (long long i = 0; i < count; ++i) {
            if (int64Property(("track-list/" + std::to_string(i) + "/id").c_str(), -1) != id ||
                trackStringAtIndex(i, "type") != "sub") continue;
            std::string codec = trackStringAtIndex(i, "codec");
            return codec != "hdmv_pgs_subtitle" && codec != "dvd_subtitle" &&
                   codec != "dvb_subtitle" && codec != "xsub" && codec != "dvb_teletext";
        }
        return false;
    }

    bool selectSecondaryId(long long id) {
        if (id < 0) {
            setStringProperty("secondary-sid", "no");
            return true;
        }
        if (id == int64Property("sid", -1)) {
            secondaryError = "Choose a different track from Primary.";
            return false;
        }
        if (!isTextSubtitleId(id)) {
            secondaryError = "Use a text subtitle for Secondary. Image subtitles can be used as Primary.";
            return false;
        }
        setStringProperty("secondary-sub-visibility", "no");
        setStringProperty("secondary-sid", std::to_string(id));
        return true;
    }

    void runSecondaryCommands() {
        std::deque<SecondaryCommand> tasks;
        { std::lock_guard<std::mutex> lock(secondaryCommandMutex); tasks.swap(secondaryCommands); }
        for (const auto &item : tasks) {
            secondaryError.clear();
            try {
            if (item.action == "select") {
                long long targetId = (long long)item.value;
                bool keepExternal = false;
                if (targetId >= 0) {
                    std::lock_guard<std::mutex> lock(secondaryExternalMutex);
                    keepExternal = secondaryExternalTrackIds.count(targetId) > 0;
                }
                if (!keepExternal) {
                    clearSecondaryExternalTracks();
                }
                selectSecondaryId(targetId);
            } else if (item.action == "delay") {
                setStringProperty("secondary-sub-delay", std::to_string(std::max(-60.0, std::min(60.0, item.value / 1000.0))));
            } else if (item.action == "load" && item.payload.empty()) {
                secondaryError = "Choose a supported subtitle file smaller than 20 MB.";
            } else if (item.action == "load" && !item.payload.empty()) {
                clearSecondaryExternalTracks();
                long long prevSid = int64Property("sid", -1);
                long long before = int64Property("track-list/count", 0);
                command({"sub-add", item.payload, "cached"});
                long long after = int64Property("track-list/count", 0);
                long long found = -1;
                std::string foundLabel;
                for (long long i = before; i < after; ++i) {
                    if (trackStringAtIndex(i, "type") != "sub") continue;
                    long long trackId = int64Property(("track-list/" + std::to_string(i) + "/id").c_str(), -1);
                    if (trackId < 0 || trackId == prevSid) continue;
                    found = trackId;
                    std::string t = trackStringAtIndex(i, "title");
                    std::string l = trackStringAtIndex(i, "lang");
                    foundLabel = !t.empty() ? t : (!l.empty() ? l : extractFilenameLabel(item.payload));
                    break;
                }
                if (found >= 0) {
                    if (prevSid < 0 && int64Property("sid", -1) == found) {
                        setStringProperty("sid", "no");
                    }
                    if (!isTextSubtitleId(found)) {
                        command({"sub-remove", std::to_string(found)});
                        secondaryError = "Use a text subtitle for Secondary. Image subtitles can be used as Primary.";
                    } else if (selectSecondaryId(found)) {
                        std::lock_guard<std::mutex> lock(secondaryExternalMutex);
                        secondaryExternalTrackIds.insert(found);
                        secondaryExternalLabel = foundLabel;
                    } else {
                        command({"sub-remove", std::to_string(found)});
                    }
                } else {
                    secondaryError = "Could not load the subtitle. Check the file or add-on and try again.";
                }
            } else if (item.action == "preferences") {
                secondaryPreferences = item.payload;
                std::ofstream file(localAppDataDirectory(L"Player") + L"\\secondary-subtitles.json", std::ios::binary | std::ios::trunc);
                if (file) file << secondaryPreferences;
                if (!file) secondaryError = "Appearance applies now, but could not be saved on this PC.";
            } else if (item.action == "restore") {
                std::ifstream file(localAppDataDirectory(L"Player") + L"\\secondary-subtitles.json", std::ios::binary);
                if (file) { char bytes[16385] = {}; file.read(bytes, 16384); secondaryPreferences.assign(bytes, (size_t)file.gcount()); }
            }
            } catch (...) { secondaryError = "Secondary subtitle settings could not be read or saved."; }
            controlsSampleRequested.store(true);
        }
    }

    void setNowPlayingMetadata(const std::string &title, const std::string &subtitle, const std::string &artworkUrl) {
        auto weakSelf = weak_from_this();
        postSmtcTask([weakSelf, title, subtitle, artworkUrl]() {
            if (auto self = weakSelf.lock()) {
                self->pendingNowPlayingTitle = title;
                self->pendingNowPlayingSubtitle = subtitle;
                self->pendingNowPlayingArtwork = artworkUrl;
                self->updateSmtcMetadataOnSmtcThread(title, subtitle, artworkUrl);
            }
        });
    }

    struct AvCommand { std::string action; std::string payload; double value; };
    std::mutex avCommandMutex;
    std::deque<AvCommand> avCommands;
    std::mutex avStatusMutex;
    std::string avStatus;
    std::string audioProfile = "off";
    std::string shaderPreset = "off";
    uint64_t avStatusSeq = 0;

    static std::string percentDecodeUtf8(const std::string &input) {
        std::string out;
        out.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            if (input[i] == '%' && i + 2 < input.size() &&
                std::isxdigit((unsigned char)input[i + 1]) &&
                std::isxdigit((unsigned char)input[i + 2])) {
                char hex[3] = {input[i + 1], input[i + 2], '\0'};
                out.push_back((char)std::strtol(hex, nullptr, 16));
                i += 2;
            } else {
                out.push_back(input[i]);
            }
        }
        return out;
    }

    static std::wstring controlsDirectoryFromUrl(const std::string &controlsUrl) {
        std::string path;
        if (controlsUrl.rfind("file:////", 0) == 0) {
            path = "//" + controlsUrl.substr(9);
        } else if (controlsUrl.rfind("file:///", 0) == 0) {
            path = controlsUrl.substr(8);
        } else if (controlsUrl.rfind("file://", 0) == 0) {
            path = "//" + controlsUrl.substr(7);
        } else if (controlsUrl.rfind("file:/", 0) == 0) {
            path = controlsUrl.substr(6);
        } else {
            return L"";
        }
        size_t q = path.find_first_of("?#");
        if (q != std::string::npos) path = path.substr(0, q);
        size_t slash = path.find_last_of('/');
        if (slash == std::string::npos) return L"";
        path = percentDecodeUtf8(path.substr(0, slash));
        const bool isDrivePath = path.size() >= 2 && std::isalpha((unsigned char)path[0]) && path[1] == ':';
        if (!isDrivePath && path.rfind("//", 0) != 0 && path.rfind("/", 0) == 0) {
            path = "/" + path;
        }
        for (char &ch : path) {
            if (ch == '/') ch = '\\';
        }
        return toWide(path);
    }

    std::wstring shaderPathForPreset(const std::string &preset) const {
        if (controlsBaseDir.empty()) return L"";
        std::wstring fileName;
        if (preset == "cas") fileName = L"shaders\\cas-sharpen.glsl";
        else if (preset == "anime") fileName = L"shaders\\anime-enhance.glsl";
        else if (preset == "clarity") fileName = L"shaders\\cinema-clarity.glsl";
        else return L"";
        std::wstring full = controlsBaseDir + L"\\" + fileName;
        if (GetFileAttributesW(full.c_str()) == INVALID_FILE_ATTRIBUTES) {
            return L"";
        }
        return full;
    }

    void setAvStatus(const std::string &status) {
        std::lock_guard<std::mutex> lock(avStatusMutex);
        avStatus = status;
        avStatusSeq++;
    }

    void enqueueAv(const std::string &action, const std::string &payload, double value) {
        {
            std::lock_guard<std::mutex> lock(avCommandMutex);
            if (shuttingDown.load() || payload.size() > 256 || !std::isfinite(value)) return;
            if (action != "screenshot" && action != "frameStep" && action != "frameBackStep" && action != "abLoop") {
                avCommands.erase(std::remove_if(avCommands.begin(), avCommands.end(),
                    [&](const AvCommand &item) { return item.action == action; }), avCommands.end());
            }
            if (avCommands.size() >= 16) avCommands.pop_front();
            avCommands.push_back({action, payload, value});
        }
        wakeupMpv();
    }

    static std::wstring screenshotTargetDirectory() {
        PWSTR picturesPath = nullptr;
        std::wstring directory;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, KF_FLAG_CREATE, nullptr, &picturesPath)) && picturesPath) {
            directory = std::wstring(picturesPath) + L"\\NuvioCinema";
            CoTaskMemFree(picturesPath);
            int res = SHCreateDirectoryExW(nullptr, directory.c_str(), nullptr);
            if (res == ERROR_SUCCESS || res == ERROR_ALREADY_EXISTS || res == ERROR_FILE_EXISTS) {
                return directory;
            }
        } else if (picturesPath) {
            CoTaskMemFree(picturesPath);
        }
        return localAppDataDirectory(L"Screenshots");
    }

    void runAvCommands() {
        std::deque<AvCommand> tasks;
        { std::lock_guard<std::mutex> lock(avCommandMutex); tasks.swap(avCommands); }
        for (const auto &item : tasks) {
            try {
                if (item.action == "brightness" || item.action == "contrast" ||
                    item.action == "saturation" || item.action == "gamma") {
                    int64_t clamped = std::max<int64_t>(-100, std::min<int64_t>(100, (int64_t)std::llround(item.value)));
                    std::lock_guard<std::mutex> lock(mpvMutex);
                    if (mpv) mpvApi().setProperty(mpv, item.action.c_str(), MPV_FORMAT_INT64, &clamped);
                } else if (item.action == "deband") {
                    setStringProperty("deband", item.value >= 0.5 ? "yes" : "no");
                } else if (item.action == "toneMapping") {
                    static const std::unordered_set<std::string> allowed = {"bt.2390", "hable", "reinhard", "clip", "auto"};
                    if (allowed.count(item.payload) > 0) {
                        setStringProperty("tone-mapping", item.payload);
                    }
                } else if (item.action == "audioDelay") {
                    double clampedMs = std::max(-5000.0, std::min(5000.0, item.value));
                    double seconds = clampedMs / 1000.0;
                    std::lock_guard<std::mutex> lock(mpvMutex);
                    if (mpv) mpvApi().setProperty(mpv, "audio-delay", MPV_FORMAT_DOUBLE, &seconds);
                } else if (item.action == "audioProfile") {
                    const std::string filter = item.payload == "loudnorm"
                        ? "lavfi=[loudnorm=I=-16:TP=-1.5:LRA=11]"
                        : (item.payload == "night" ? "lavfi=[dynaudnorm=f=150:g=15:p=0.9:m=10]" : "");
                    const std::string nextProfile =
                        (item.payload == "loudnorm" || item.payload == "night") ? item.payload : "off";
                    int afRes = setStringPropertyResult("af", filter);
                    if (afRes >= 0) {
                        audioProfile = nextProfile;
                        setAvStatus("");
                    } else {
                        setAvStatus("Audio normalization unavailable: " + mpvApi().errorText(afRes));
                    }
                } else if (item.action == "shaderPreset") {
                    if (item.payload == "off") {
                        int clrRes = commandResult({"change-list", "glsl-shaders", "clr", ""});
                        if (clrRes >= 0) {
                            shaderPreset = "off";
                            setAvStatus("");
                        } else {
                            setAvStatus("Could not clear shaders: " + mpvApi().errorText(clrRes));
                        }
                    } else if (item.payload == "cas" || item.payload == "anime" || item.payload == "clarity") {
                        std::wstring shaderPath = shaderPathForPreset(item.payload);
                        if (!shaderPath.empty()) {
                            int clrRes = commandResult({"change-list", "glsl-shaders", "clr", ""});
                            int addRes = clrRes >= 0
                                ? commandResult({"change-list", "glsl-shaders", "append", toUtf8(shaderPath)})
                                : clrRes;
                            if (addRes >= 0) {
                                shaderPreset = item.payload;
                                setAvStatus("");
                            } else {
                                setAvStatus("Shader failed: " + mpvApi().errorText(addRes));
                            }
                        } else {
                            setAvStatus("Shader preset file unavailable.");
                        }
                    }
                } else if (item.action == "frameStep") {
                    commandResult({"frame-step"});
                } else if (item.action == "frameBackStep") {
                    commandResult({"frame-back-step"});
                } else if (item.action == "abLoop") {
                    commandResult({"ab-loop"});
                } else if (item.action == "abLoopClear") {
                    setStringProperty("ab-loop-a", "no");
                    setStringProperty("ab-loop-b", "no");
                } else if (item.action == "resetVideo") {
                    int64_t zero = 0;
                    {
                        std::lock_guard<std::mutex> lock(mpvMutex);
                        if (mpv) {
                            mpvApi().setProperty(mpv, "brightness", MPV_FORMAT_INT64, &zero);
                            mpvApi().setProperty(mpv, "contrast", MPV_FORMAT_INT64, &zero);
                            mpvApi().setProperty(mpv, "saturation", MPV_FORMAT_INT64, &zero);
                            mpvApi().setProperty(mpv, "gamma", MPV_FORMAT_INT64, &zero);
                        }
                    }
                    setStringProperty("deband", "yes");
                    setStringProperty("tone-mapping", "bt.2390");
                    commandResult({"change-list", "glsl-shaders", "clr", ""});
                    shaderPreset = "off";
                    setAvStatus("");
                } else if (item.action == "resetAudio") {
                    double zero = 0.0;
                    {
                        std::lock_guard<std::mutex> lock(mpvMutex);
                        if (mpv) mpvApi().setProperty(mpv, "audio-delay", MPV_FORMAT_DOUBLE, &zero);
                    }
                    setStringProperty("af", "");
                    audioProfile = "off";
                    setAvStatus("");
                } else if (item.action == "screenshot") {
                    std::wstring dir = screenshotTargetDirectory();
                    SYSTEMTIME st = {};
                    GetLocalTime(&st);
                    wchar_t nameBuf[64] = {};
                    std::swprintf(nameBuf, sizeof(nameBuf) / sizeof(nameBuf[0]),
                        L"NuvioCinema-%04u%02u%02u-%02u%02u%02u-%03u.png",
                        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
                    std::wstring fullPath = dir + L"\\" + nameBuf;
                    std::string utf8Path = toUtf8(fullPath);
                    int shotResult = commandResult({"screenshot-to-file", utf8Path, "subtitles"});
                    if (shotResult >= 0 && GetFileAttributesW(fullPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        setAvStatus("Saved screenshot: " + toUtf8(nameBuf));
                    } else if (shotResult < 0) {
                        setAvStatus("Screenshot failed: " + mpvApi().errorText(shotResult));
                    } else {
                        setAvStatus("Screenshot file could not be written.");
                    }
                }
            } catch (...) {
                setAvStatus("Video/audio adjustment failed.");
            }
            controlsSampleRequested.store(true);
        }
    }

    void addSubtitleUrl(const std::string &url) {
        if (url.empty()) return;
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, url]() {
            auto self = weakSelf.lock();
            if (!self) return;
            self->command({"sub-add", url, "select"});
            {
                std::lock_guard<std::mutex> lock(self->mpvMutex);
                self->refreshTrackCachesLocked();
            }
            self->controlsSampleRequested.store(true);
        });
    }

    void removeExternalSubtitles() {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf]() {
            auto self = weakSelf.lock();
            if (!self) return;
            self->removeExternalSubtitleTracks();
            self->setStringProperty("sid", "no");
            {
                std::lock_guard<std::mutex> lock(self->mpvMutex);
                self->refreshTrackCachesLocked();
            }
            self->controlsSampleRequested.store(true);
        });
    }

    void removeExternalSubtitlesAndSelect(int trackId) {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, trackId]() {
            auto self = weakSelf.lock();
            if (!self) return;
            self->removeExternalSubtitleTracks();
            {
                std::lock_guard<std::mutex> lock(self->mpvMutex);
                if (!self->mpv) return;
                if (trackId >= 0) {
                    int64_t id = trackId;
                    mpvApi().setProperty(self->mpv, "sid", MPV_FORMAT_INT64, &id);
                } else {
                    mpvApi().setPropertyString(self->mpv, "sid", "no");
                }
                self->refreshTrackCachesLocked();
            }
            self->controlsSampleRequested.store(true);
        });
    }

    void setSubtitleVisible(bool visible) {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, visible]() {
            auto self = weakSelf.lock();
            if (!self) return;
            std::lock_guard<std::mutex> lock(self->mpvMutex);
            if (!self->mpv) return;
            mpvApi().setPropertyString(self->mpv, "sub-visibility", visible ? "yes" : "no");
        });
    }

    void setSubtitleDelayMs(int delayMs) {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, delayMs]() {
            auto self = weakSelf.lock();
            if (!self) return;
            std::lock_guard<std::mutex> lock(self->mpvMutex);
            if (!self->mpv) return;
            int clamped = std::max(-60000, std::min(60000, delayMs));
            double delaySeconds = (double)clamped / 1000.0;
            mpvApi().setProperty(self->mpv, "sub-delay", MPV_FORMAT_DOUBLE, &delaySeconds);
        });
    }

    void applySubtitleAppearance(
        const std::string &font,
        const std::string &fontsDir,
        const std::string &shadowColor,
        double shadowOffset
    ) {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, font, fontsDir, shadowColor, shadowOffset]() {
            auto self = weakSelf.lock();
            if (!self) return;
            if (!fontsDir.empty()) self->setStringProperty("sub-fonts-dir", fontsDir);
            self->setStringProperty("sub-font", font);
            self->setStringProperty("sub-shadow-color", shadowColor);
            std::lock_guard<std::mutex> lock(self->mpvMutex);
            if (!self->mpv) return;
            double offset = shadowOffset;
            mpvApi().setProperty(self->mpv, "sub-shadow-offset", MPV_FORMAT_DOUBLE, &offset);
        });
    }

    void applySubtitleStyle(
        const std::string &textColor,
        const std::string &backgroundColor,
        const std::string &outlineColor,
        double outlineSize,
        bool bold,
        double fontSize,
        int subPos,
        bool useLibass,
        bool stripSdh
    ) {
        auto weakSelf = weak_from_this();
        enqueueMpvTask([weakSelf, textColor, backgroundColor, outlineColor, outlineSize, bold, fontSize, subPos, useLibass, stripSdh]() {
            auto self = weakSelf.lock();
            if (!self) return;
            self->applySubtitleStyleOnMpvThread(
                textColor, backgroundColor, outlineColor, outlineSize, bold, fontSize, subPos, useLibass, stripSdh
            );
        });
    }

    void applySubtitleStyleOnMpvThread(
        const std::string &textColor,
        const std::string &backgroundColor,
        const std::string &outlineColor,
        double outlineSize,
        bool bold,
        double fontSize,
        int subPos,
        bool useLibass,
        bool stripSdh
    ) {
        double size = std::max(18.0, std::min(96.0, fontSize));
        int64_t position = std::max(0, std::min(150, subPos));
        double scale = 1.0;
        double outline = std::max(0.0, std::min(8.0, outlineSize));
        std::string resolvedTextColor = textColor.empty() ? "#FFFFFFFF" : textColor;
        std::string resolvedBackgroundColor = backgroundColor.empty() ? "#00000000" : backgroundColor;
        std::string resolvedOutlineColor = outlineColor.empty() ? "#FF000000" : outlineColor;

        bool modeChanged = !hasAppliedSubtitleStyle || appliedSubtitleUseLibass != useLibass;
        bool sizeChanged = !hasAppliedSubtitleStyle || appliedSubtitleFontSize != size;
        bool positionChanged = !hasAppliedSubtitleStyle || appliedSubtitlePosition != position;
        bool boldChanged = !hasAppliedSubtitleStyle || appliedSubtitleBold != bold;
        bool textColorChanged = !hasAppliedSubtitleStyle || appliedSubtitleTextColor != resolvedTextColor;
        bool backgroundColorChanged =
            !hasAppliedSubtitleStyle || appliedSubtitleBackgroundColor != resolvedBackgroundColor;
        bool outlineColorChanged =
            !hasAppliedSubtitleStyle || appliedSubtitleOutlineColor != resolvedOutlineColor;
        bool outlineSizeChanged = !hasAppliedSubtitleStyle || appliedSubtitleOutlineSize != outline;
        bool stripSdhChanged = !hasAppliedSubtitleStyle || appliedSubtitleStripSdh != stripSdh;

        if (modeChanged) {
            setStringProperty("sub-ass-override", "scale");
        }
        if (modeChanged) {
            std::lock_guard<std::mutex> lock(mpvMutex);
            if (!mpv) return;
            const char *styleOverridesCommand[] = {"change-list", "sub-ass-style-overrides", "clr", "", nullptr};
            mpvApi().command(mpv, styleOverridesCommand);
        }
        if (modeChanged || sizeChanged || positionChanged) {
            std::lock_guard<std::mutex> lock(mpvMutex);
            if (!mpv) return;
            if (modeChanged || sizeChanged) {
                mpvApi().setProperty(mpv, "sub-scale", MPV_FORMAT_DOUBLE, &scale);
                mpvApi().setProperty(mpv, "sub-font-size", MPV_FORMAT_DOUBLE, &size);
            }
            if (modeChanged || positionChanged) {
                mpvApi().setProperty(mpv, "sub-pos", MPV_FORMAT_INT64, &position);
            }
        }

        {
            if (modeChanged || textColorChanged) {
                setStringProperty("sub-color", resolvedTextColor);
            }
            if (modeChanged || backgroundColorChanged) {
                setStringProperty("sub-back-color", resolvedBackgroundColor);
                setStringProperty(
                    "sub-border-style",
                    resolvedBackgroundColor.rfind("#00", 0) == 0 ? "outline-and-shadow" : "background-box"
                );
            }
            if (modeChanged || outlineColorChanged) {
                setStringProperty("sub-outline-color", resolvedOutlineColor);
            }
            if (modeChanged || boldChanged) {
                setStringProperty("sub-bold", bold ? "yes" : "no");
            }
            if (modeChanged || outlineSizeChanged) {
                std::lock_guard<std::mutex> lock(mpvMutex);
                if (!mpv) return;
                mpvApi().setProperty(mpv, "sub-outline-size", MPV_FORMAT_DOUBLE, &outline);
            }
        }
        if (stripSdhChanged) {
            setStringProperty("sub-filter-sdh", stripSdh ? "yes" : "no");
            setStringProperty("sub-filter-sdh-harder", stripSdh ? "yes" : "no");
        }

        hasAppliedSubtitleStyle = true;
        appliedSubtitleUseLibass = useLibass;
        appliedSubtitleTextColor = resolvedTextColor;
        appliedSubtitleBackgroundColor = resolvedBackgroundColor;
        appliedSubtitleOutlineColor = resolvedOutlineColor;
        appliedSubtitleOutlineSize = outline;
        appliedSubtitleBold = bold;
        appliedSubtitleFontSize = size;
        appliedSubtitlePosition = position;
        appliedSubtitleStripSdh = stripSdh;
    }

private:
    HWND hostHwnd = nullptr;
    HWND containerHwnd = nullptr;
    HWND messageHwnd = nullptr;
    DWORD uiThreadId = 0;
    bool didOleInitialize = false;
    std::thread uiThread;

    std::wstring controlsBaseDir;
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webView;
    EventRegistrationToken messageToken = {};
    EventRegistrationToken acceleratorToken = {};
    EventRegistrationToken processFailedToken = {};
    std::string activeControlsUrl;
    int webViewRetryAttempt = 0;
    bool webViewStarting = false;
    bool countedActiveWebView = false;
    uint64_t webViewGeneration = 0;
    std::chrono::steady_clock::time_point webViewAttemptStartedAt{};
    static constexpr int kMaxWebViewRetries = 8;

    // Dedicated STA thread & hidden top-level WS_POPUP window for Windows SMTC.
    std::thread smtcThread;
    std::atomic<HWND> smtcHwnd{nullptr};
    std::atomic_bool smtcStopping{false};
    std::mutex smtcTaskMutex;
    std::deque<std::function<void()>> smtcTasks;
    ComPtr<ABI::Windows::Media::ISystemMediaTransportControls> smtc;
    EventRegistrationToken smtcButtonToken = {};
    bool smtcHasButtonToken = false;
    int lastSmtcPlaybackStatus = -1;
    std::atomic_int lastPostedSmtcPaused{-1};
    std::string pendingNowPlayingTitle;
    std::string pendingNowPlayingSubtitle;
    std::string pendingNowPlayingArtwork;

    std::mutex uiTaskMutex;
    std::deque<std::function<void()>> uiTasks;

    std::mutex mpvTaskMutex;
    std::deque<std::function<void()>> mpvTasks;

    std::mutex trackCacheMutex;
    std::string cachedAudioTracksJson = "[]";
    std::string cachedSubtitleTracksJson = "[]";
    std::atomic_bool cachedPaused{true};
    std::atomic_bool cachedEnded{false};
    std::atomic<double> cachedSpeed{1.0};
    std::atomic<double> cachedVolume{1.0};

    LONG lastLayoutWidth = -1;
    LONG lastLayoutHeight = -1;
    bool lastLayoutHasController = false;
    bool hasInitialContainerLayout = false;

    std::atomic_bool controlsSampleRequested{false};
    std::atomic_bool controlsSamplePending{false};
    bool controlsScriptInFlight = false; // Native UI thread only.
    std::mutex mpvMutex;
    mpv_handle *mpv = nullptr;
    std::thread eventThread;
    std::atomic_bool stopping = false;
    std::atomic_bool shuttingDown = false;
    std::atomic_bool hwdecLogged = false;  // one-shot log for hwdec-current

    bool hasAppliedSubtitleStyle = false;
    bool appliedSubtitleUseLibass = false;
    std::string appliedSubtitleTextColor;
    std::string appliedSubtitleBackgroundColor;
    std::string appliedSubtitleOutlineColor;
    double appliedSubtitleOutlineSize = 0.0;
    bool appliedSubtitleBold = false;
    double appliedSubtitleFontSize = 0.0;
    int64_t appliedSubtitlePosition = 0;
    bool appliedSubtitleStripSdh = false;

    JavaVM *javaVm = nullptr;
    jobject eventSink = nullptr;
    jmethodID eventMethod = nullptr;

    std::atomic_bool controlsWebReady = false;
    std::atomic_bool layoutSubviewsPending = false;
    std::mutex controlsMutex;
    std::string pendingControlsJson;
    double initialStartSeconds = 0.0;

    friend LRESULT CALLBACK messageWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    friend LRESULT CALLBACK containerWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    friend LRESULT CALLBACK smtcWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    void runNativeUiThread(
        std::string controlsUrl,
        std::shared_ptr<InitializationState> initState
    ) {
        std::string failure;
        try {
            initializeOnNativeUiThread(controlsUrl);
        } catch (const std::exception &error) {
            failure = error.what();
            cleanupUiResources();
        }

        {
            std::lock_guard<std::mutex> lock(initState->mutex);
            initState->failure = failure;
            initState->complete = true;
        }
        initState->cv.notify_one();

        if (!failure.empty()) {
            return;
        }

        JavaVM *vm = javaVm;
        bool attachedJvm = false;
        if (vm) {
            JNIEnv *env = nullptr;
            if (vm->GetEnv((void **)&env, JNI_VERSION_1_6) == JNI_EDETACHED) {
                if (vm->AttachCurrentThreadAsDaemon((void **)&env, nullptr) == JNI_OK) {
                    attachedJvm = true;
                }
            }
        }

        MSG msg = {};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (attachedJvm && vm) {
            vm->DetachCurrentThread();
        }
    }

    void initializeOnNativeUiThread(const std::string &controlsUrl) {
        registerWindowClasses();
        uiThreadId = GetCurrentThreadId();
        controlsBaseDir = controlsDirectoryFromUrl(controlsUrl);
        HRESULT oleResult = OleInitialize(nullptr);
        didOleInitialize = SUCCEEDED(oleResult);
        if (FAILED(oleResult)) {
            throw std::runtime_error(hresultMessage("OleInitialize", oleResult));
        }

        messageHwnd = CreateWindowExW(
            0,
            kMessageWindowClass,
            L"",
            0,
            0,
            0,
            0,
            0,
            HWND_MESSAGE,
            nullptr,
            gModule,
            this
        );
        if (!messageHwnd) {
            throw std::runtime_error("Unable to create Windows player message window.");
        }

        RECT bounds = {};
        GetClientRect(hostHwnd, &bounds);
        LONG width = std::max<LONG>(1, bounds.right - bounds.left);
        LONG height = std::max<LONG>(1, bounds.bottom - bounds.top);

        containerHwnd = CreateWindowExW(
            0,
            kContainerWindowClass,
            L"",
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
            0,
            0,
            width,
            height,
            hostHwnd,
            nullptr,
            gModule,
            this
        );
        if (!containerHwnd) {
            throw std::runtime_error("Unable to create native player container window.");
        }

        if (!SetTimer(messageHwnd, NUVIO_TIMER_ID, 500, nullptr)) {
            throw std::runtime_error("Unable to start native player timer.");
        }

        auto weakSelf = weak_from_this();
        postUiTask([weakSelf, controlsUrl]() {
            auto self = weakSelf.lock();
            if (!self || self->shuttingDown.load()) return;
            self->layoutNativeSubviews(/*force=*/true);
            try {
                self->startWebView(controlsUrl);
            } catch (const std::exception &error) {
                std::fprintf(stderr, "[NuvioCinema] startWebView failed: %s\n", error.what());
            }
        });
    }

    void processSmtcTasks() {
        std::deque<std::function<void()>> tasks;
        {
            std::lock_guard<std::mutex> lock(smtcTaskMutex);
            tasks.swap(smtcTasks);
        }
        for (auto &task : tasks) {
            if (smtcStopping.load() || shuttingDown.load()) break;
            task();
        }
    }

    void postSmtcTask(std::function<void()> task) {
        if (shuttingDown.load() || smtcStopping.load()) return;
        {
            std::lock_guard<std::mutex> lock(smtcTaskMutex);
            if (shuttingDown.load() || smtcStopping.load()) return;
            if (smtcTasks.size() >= 64) smtcTasks.pop_front();
            smtcTasks.push_back(std::move(task));
        }
        HWND target = smtcHwnd.load();
        if (target) {
            PostMessageW(target, WM_NUVIO_SMTC_TASK, 0, 0);
        }
    }

    void postSmtcPlaybackStatus(bool paused) {
        const int nextPaused = paused ? 1 : 0;
        if (lastPostedSmtcPaused.exchange(nextPaused) == nextPaused) return;
        auto weakSelf = weak_from_this();
        postSmtcTask([weakSelf, paused]() {
            if (auto self = weakSelf.lock()) {
                self->updateSmtcPlaybackStatusOnSmtcThread(paused);
            }
        });
    }

    void runSmtcThread() {
        registerWindowClasses();
        HRESULT roResult = RoInitialize(RO_INIT_SINGLETHREADED);
        const bool didRoInit = SUCCEEDED(roResult);

        HWND window = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kSmtcWindowClass,
            L"Nuvio Cinema",
            WS_POPUP,
            0,
            0,
            0,
            0,
            nullptr,
            nullptr,
            gModule,
            this
        );
        smtcHwnd.store(window);

        if (window && !smtcStopping.load() && !shuttingDown.load()) {
            initializeSmtcOnSmtcThread(window);
            processSmtcTasks();
            MSG msg = {};
            while (!smtcStopping.load() && !shuttingDown.load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }

        cleanupSmtcOnSmtcThread();
        HWND toDestroy = smtcHwnd.exchange(nullptr);
        if (toDestroy && IsWindow(toDestroy)) {
            DestroyWindow(toDestroy);
        }
        if (didRoInit) {
            RoUninitialize();
        }
    }

    void initializeSmtcOnSmtcThread(HWND targetWindow) {
        if (!targetWindow || !IsWindow(targetWindow)) return;

        ComPtr<ISystemMediaTransportControlsInterop> interop;
        HRESULT hr = RoGetActivationFactory(
            HStringReference(RuntimeClass_Windows_Media_SystemMediaTransportControls).Get(),
            IID_PPV_ARGS(&interop)
        );
        if (FAILED(hr) || !interop) return;

        ComPtr<ABI::Windows::Media::ISystemMediaTransportControls> controls;
        hr = interop->GetForWindow(targetWindow, IID_PPV_ARGS(&controls));
        if (FAILED(hr) || !controls) return;

        smtc = controls;
        smtc->put_IsEnabled(TRUE);
        smtc->put_IsPlayEnabled(TRUE);
        smtc->put_IsPauseEnabled(TRUE);
        smtc->put_IsStopEnabled(TRUE);
        smtc->put_IsNextEnabled(TRUE);
        smtc->put_IsPreviousEnabled(TRUE);

        auto weakSelf = weak_from_this();
        hr = smtc->add_ButtonPressed(
            Callback<ABI::Windows::Foundation::ITypedEventHandler<
                ABI::Windows::Media::SystemMediaTransportControls *,
                ABI::Windows::Media::SystemMediaTransportControlsButtonPressedEventArgs *>>(
                [weakSelf](
                    ABI::Windows::Media::ISystemMediaTransportControls *,
                    ABI::Windows::Media::ISystemMediaTransportControlsButtonPressedEventArgs *args
                ) -> HRESULT {
                    auto owner = weakSelf.lock();
                    if (!owner || owner->shuttingDown.load() || !args) return S_OK;
                    ABI::Windows::Media::SystemMediaTransportControlsButton button =
                        ABI::Windows::Media::SystemMediaTransportControlsButton_Play;
                    if (FAILED(args->get_Button(&button))) return S_OK;
                    owner->enqueueMpvTask([weakSelf, button]() {
                        auto mpvOwner = weakSelf.lock();
                        if (!mpvOwner || mpvOwner->shuttingDown.load()) return;
                        switch (button) {
                            case ABI::Windows::Media::SystemMediaTransportControlsButton_Play: {
                                if (mpvOwner->flagProperty("eof-reached", false)) {
                                    std::lock_guard<std::mutex> lock(mpvOwner->mpvMutex);
                                    if (mpvOwner->mpv) {
                                        const char *cmd[] = {"seek", "0.000000", "absolute+keyframes", nullptr};
                                        mpvApi().command(mpvOwner->mpv, cmd);
                                    }
                                }
                                {
                                    std::lock_guard<std::mutex> lock(mpvOwner->mpvMutex);
                                    if (mpvOwner->mpv) {
                                        int flag = 0;
                                        mpvApi().setProperty(mpvOwner->mpv, "pause", MPV_FORMAT_FLAG, &flag);
                                    }
                                }
                                mpvOwner->cachedPaused.store(false);
                                mpvOwner->postSmtcPlaybackStatus(false);
                                mpvOwner->sendPlayerEvent("setPlaybackStateQuiet", 1.0);
                                mpvOwner->controlsSampleRequested.store(true);
                                break;
                            }
                            case ABI::Windows::Media::SystemMediaTransportControlsButton_Pause:
                            case ABI::Windows::Media::SystemMediaTransportControlsButton_Stop: {
                                {
                                    std::lock_guard<std::mutex> lock(mpvOwner->mpvMutex);
                                    if (mpvOwner->mpv) {
                                        int flag = 1;
                                        mpvApi().setProperty(mpvOwner->mpv, "pause", MPV_FORMAT_FLAG, &flag);
                                    }
                                }
                                mpvOwner->cachedPaused.store(true);
                                mpvOwner->postSmtcPlaybackStatus(true);
                                mpvOwner->sendPlayerEvent("setPlaybackStateQuiet", 0.0);
                                mpvOwner->controlsSampleRequested.store(true);
                                break;
                            }
                            case ABI::Windows::Media::SystemMediaTransportControlsButton_Next:
                                mpvOwner->sendPlayerEvent("keyboardSeekForward", 0.0);
                                break;
                            case ABI::Windows::Media::SystemMediaTransportControlsButton_Previous:
                                mpvOwner->sendPlayerEvent("keyboardSeekBack", 0.0);
                                break;
                            default:
                                break;
                        }
                    });
                    return S_OK;
                }
            ).Get(),
            &smtcButtonToken
        );
        smtcHasButtonToken = SUCCEEDED(hr);
    }

    void updateSmtcPlaybackStatusOnSmtcThread(bool paused) {
        if (!smtc || shuttingDown.load() || smtcStopping.load()) return;
        const int nextStatus = paused
            ? (int)ABI::Windows::Media::MediaPlaybackStatus_Paused
            : (int)ABI::Windows::Media::MediaPlaybackStatus_Playing;
        if (nextStatus == lastSmtcPlaybackStatus) return;
        lastSmtcPlaybackStatus = nextStatus;
        smtc->put_PlaybackStatus((ABI::Windows::Media::MediaPlaybackStatus)nextStatus);
    }

    void updateSmtcMetadataOnSmtcThread(
        const std::string &title,
        const std::string &subtitle,
        const std::string &artworkUrl
    ) {
        if (!smtc || shuttingDown.load() || smtcStopping.load()) return;
        ComPtr<ABI::Windows::Media::ISystemMediaTransportControlsDisplayUpdater> updater;
        if (FAILED(smtc->get_DisplayUpdater(&updater)) || !updater) return;
        updater->put_Type(ABI::Windows::Media::MediaPlaybackType_Video);

        ComPtr<ABI::Windows::Media::IVideoDisplayProperties> videoProps;
        if (SUCCEEDED(updater->get_VideoProperties(&videoProps)) && videoProps) {
            std::wstring wideTitle = toWide(title.empty() ? std::string("Nuvio Cinema") : title);
            std::wstring wideSubtitle = toWide(subtitle);
            videoProps->put_Title(HStringReference(wideTitle.c_str()).Get());
            videoProps->put_Subtitle(HStringReference(wideSubtitle.c_str()).Get());
        }

        if (artworkUrl.rfind("https://", 0) == 0 || artworkUrl.rfind("http://", 0) == 0) {
            std::wstring wideUrl = toWide(artworkUrl);
            ComPtr<ABI::Windows::Foundation::IUriRuntimeClassFactory> uriFactory;
            if (SUCCEEDED(RoGetActivationFactory(
                    HStringReference(RuntimeClass_Windows_Foundation_Uri).Get(),
                    IID_PPV_ARGS(&uriFactory))) && uriFactory) {
                ComPtr<ABI::Windows::Foundation::IUriRuntimeClass> uri;
                if (SUCCEEDED(uriFactory->CreateUri(HStringReference(wideUrl.c_str()).Get(), &uri)) && uri) {
                    ComPtr<ABI::Windows::Storage::Streams::IRandomAccessStreamReferenceStatics> streamStatics;
                    if (SUCCEEDED(RoGetActivationFactory(
                            HStringReference(RuntimeClass_Windows_Storage_Streams_RandomAccessStreamReference).Get(),
                            IID_PPV_ARGS(&streamStatics))) && streamStatics) {
                        ComPtr<ABI::Windows::Storage::Streams::IRandomAccessStreamReference> thumbnail;
                        if (SUCCEEDED(streamStatics->CreateFromUri(uri.Get(), &thumbnail)) && thumbnail) {
                            updater->put_Thumbnail(thumbnail.Get());
                        }
                    }
                }
            }
        } else {
            updater->put_Thumbnail(nullptr);
        }
        updater->Update();
    }

    void cleanupSmtcOnSmtcThread() {
        if (smtc) {
            if (smtcHasButtonToken) {
                smtc->remove_ButtonPressed(smtcButtonToken);
                smtcHasButtonToken = false;
                smtcButtonToken = {};
            }
            ComPtr<ABI::Windows::Media::ISystemMediaTransportControlsDisplayUpdater> updater;
            if (SUCCEEDED(smtc->get_DisplayUpdater(&updater)) && updater) {
                updater->ClearAll();
                updater->Update();
            }
            smtc->put_PlaybackStatus(ABI::Windows::Media::MediaPlaybackStatus_Closed);
            smtc->put_IsEnabled(FALSE);
            smtc.Reset();
        }
        lastSmtcPlaybackStatus = -1;
    }

    void releaseWebViewResources() {
        ++webViewGeneration;
        if (messageHwnd) {
            KillTimer(messageHwnd, NUVIO_WEBVIEW_RETRY_TIMER_ID);
        }
        if (webView && processFailedToken.value != 0) {
            webView->remove_ProcessFailed(processFailedToken);
            processFailedToken.value = 0;
        }
        if (webView && messageToken.value != 0) {
            webView->remove_WebMessageReceived(messageToken);
            messageToken.value = 0;
        }
        if (controller && acceleratorToken.value != 0) {
            controller->remove_AcceleratorKeyPressed(acceleratorToken);
            acceleratorToken.value = 0;
        }
        if (controller) {
            controller->Close();
            controller.Reset();
        }
        webView.Reset();
        environment.Reset();
        if (countedActiveWebView) {
            countedActiveWebView = false;
            gActiveWebViewCount.fetch_sub(1);
        }
        controlsWebReady.store(false);
        controlsScriptInFlight = false;
        webViewStarting = false;
    }

    void scheduleWebViewRetry(const char *stage, HRESULT hr) {
        if (shuttingDown.load()) return;
        std::fprintf(
            stderr,
            "[NuvioCinema] WebView2 %s failed (hr=0x%08lX), attempt %d/%d\n",
            stage,
            static_cast<unsigned long>(hr),
            webViewRetryAttempt,
            kMaxWebViewRetries
        );
        releaseWebViewResources();
        if (webViewRetryAttempt >= kMaxWebViewRetries || !messageHwnd) {
            return;
        }
        static constexpr UINT kRetryDelaysMs[kMaxWebViewRetries] = {
            200, 350, 500, 750, 1000, 1500, 2000, 2500
        };
        const UINT delayMs = kRetryDelaysMs[webViewRetryAttempt];
        ++webViewRetryAttempt;
        SetTimer(messageHwnd, NUVIO_WEBVIEW_RETRY_TIMER_ID, delayMs, nullptr);
    }

    void cleanupUiResources() {
        if (messageHwnd) {
            KillTimer(messageHwnd, NUVIO_TIMER_ID);
        }
        {
            std::lock_guard<std::mutex> lock(uiTaskMutex);
            uiTasks.clear();
        }
        releaseWebViewResources();
        if (containerHwnd) {
            DestroyWindow(containerHwnd);
            containerHwnd = nullptr;
        }
        if (messageHwnd) {
            HWND hwnd = messageHwnd;
            messageHwnd = nullptr;
            DestroyWindow(hwnd);
        }
        if (didOleInitialize) {
            OleUninitialize();
            didOleInitialize = false;
        }
    }

    void postUiTask(std::function<void()> task) {
        {
            std::lock_guard<std::mutex> lock(uiTaskMutex);
            if (shuttingDown.load()) return;
            uiTasks.push_back(std::move(task));
        }
        HWND target = messageHwnd;
        if (target) {
            PostMessageW(target, WM_NUVIO_TASK, 0, 0);
        }
    }

    void sendUiTask(std::function<void()> task, bool allowDuringShutdown = false) {
        if (GetCurrentThreadId() == uiThreadId || !messageHwnd) {
            task();
            return;
        }

        auto done = std::make_shared<bool>(false);
        auto doneMutex = std::make_shared<std::mutex>();
        auto doneCv = std::make_shared<std::condition_variable>();
        {
            std::lock_guard<std::mutex> lock(uiTaskMutex);
            if (shuttingDown.load() && !allowDuringShutdown) return;
            uiTasks.push_back([task = std::move(task), done, doneMutex, doneCv]() mutable {
                task();
                {
                    std::lock_guard<std::mutex> doneLock(*doneMutex);
                    *done = true;
                }
                doneCv->notify_one();
            });
        }
        // Both of these were unbounded, so a UI thread that had stopped pumping (already quit, or
        // stuck inside WebView2 teardown) blocked the caller forever. During shutdown that left the
        // player's windows alive on top of the AWT host, swallowing all input while video kept
        // playing. Bound both: a stalled UI thread now costs a short delay, not a permanent hang.
        DWORD_PTR sendResult = 0;
        SendMessageTimeoutW(
            messageHwnd, WM_NUVIO_TASK, 0, 0,
            SMTO_ABORTIFHUNG | SMTO_NORMAL, kUiTaskTimeoutMs, &sendResult
        );

        std::unique_lock<std::mutex> waitLock(*doneMutex);
        doneCv->wait_for(waitLock, std::chrono::milliseconds(kUiTaskTimeoutMs), [&]() { return *done; });
    }

    void startWebView(const std::string &controlsUrl) {
        activeControlsUrl = controlsUrl;
        webViewStarting = true;
        webViewAttemptStartedAt = std::chrono::steady_clock::now();
        const uint64_t generation = webViewGeneration;

        std::wstring userDataDir;
        try {
            userDataDir = webViewUserDataDirectory();
        } catch (const std::exception &error) {
            std::fprintf(stderr, "[NuvioCinema] webViewUserDataDirectory failed: %s\n", error.what());
            scheduleWebViewRetry("UserDataDir", E_FAIL);
            return;
        }
        auto weakSelf = weak_from_this();
        HRESULT result = CreateCoreWebView2EnvironmentWithOptions(
            nullptr,
            userDataDir.c_str(),
            nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [weakSelf, controlsUrl, generation](HRESULT envResult, ICoreWebView2Environment *createdEnvironment) -> HRESULT {
                    auto self = weakSelf.lock();
                    if (!self || self->shuttingDown.load() || self->webViewGeneration != generation) return S_OK;
                    if (FAILED(envResult) || !createdEnvironment) {
                        self->scheduleWebViewRetry("CreateEnvironmentCompleted", FAILED(envResult) ? envResult : E_FAIL);
                        return S_OK;
                    }
                    self->environment = createdEnvironment;
                    auto controllerWeakSelf = weakSelf;
                    HRESULT controllerResult = createdEnvironment->CreateCoreWebView2Controller(
                        self->containerHwnd,
                        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                            [controllerWeakSelf, controlsUrl, generation](HRESULT controllerResult, ICoreWebView2Controller *createdController) -> HRESULT {
                                auto controllerSelf = controllerWeakSelf.lock();
                                if (!controllerSelf || controllerSelf->shuttingDown.load() || controllerSelf->webViewGeneration != generation) {
                                    if (createdController) {
                                        createdController->Close();
                                    }
                                    return S_OK;
                                }
                                if (FAILED(controllerResult) || !createdController) {
                                    controllerSelf->scheduleWebViewRetry("CreateControllerCompleted", FAILED(controllerResult) ? controllerResult : E_FAIL);
                                    return S_OK;
                                }
                                controllerSelf->controller = createdController;
                                createdController->get_CoreWebView2(&controllerSelf->webView);
                                if (!controllerSelf->webView) {
                                    controllerSelf->scheduleWebViewRetry("GetCoreWebView2", E_POINTER);
                                    return S_OK;
                                }

                                recordWebView2BrowserPid(controllerSelf->webView.Get());
                                if (!controllerSelf->countedActiveWebView) {
                                    controllerSelf->countedActiveWebView = true;
                                    gActiveWebViewCount.fetch_add(1);
                                }

                                ComPtr<ICoreWebView2Controller2> controller2;
                                if (SUCCEEDED(createdController->QueryInterface(IID_PPV_ARGS(&controller2))) && controller2) {
                                    COREWEBVIEW2_COLOR transparent = {0, 0, 0, 0};
                                    controller2->put_DefaultBackgroundColor(transparent);
                                }

                                ComPtr<ICoreWebView2Settings> settings;
                                if (SUCCEEDED(controllerSelf->webView->get_Settings(&settings)) && settings) {
                                    settings->put_AreDefaultContextMenusEnabled(FALSE);
                                    settings->put_IsStatusBarEnabled(FALSE);
                                }

                                auto processFailedWeakSelf = controllerWeakSelf;
                                controllerSelf->webView->add_ProcessFailed(
                                    Callback<ICoreWebView2ProcessFailedEventHandler>(
                                        [processFailedWeakSelf, generation](ICoreWebView2 *, ICoreWebView2ProcessFailedEventArgs *args) -> HRESULT {
                                            auto failedSelf = processFailedWeakSelf.lock();
                                            if (!failedSelf || failedSelf->shuttingDown.load() || failedSelf->webViewGeneration != generation) return S_OK;
                                            COREWEBVIEW2_PROCESS_FAILED_KIND kind = COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED;
                                            if (args) {
                                                args->get_ProcessFailedKind(&kind);
                                            }
                                            if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED ||
                                                kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
                                                kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE) {
                                                failedSelf->postUiTask([processFailedWeakSelf, generation]() {
                                                    if (auto target = processFailedWeakSelf.lock()) {
                                                        if (!target->shuttingDown.load() && target->webViewGeneration == generation) {
                                                            target->scheduleWebViewRetry("ProcessFailed", E_FAIL);
                                                        }
                                                    }
                                                });
                                            }
                                            return S_OK;
                                        }
                                    ).Get(),
                                    &controllerSelf->processFailedToken
                                );

                                auto acceleratorWeakSelf = controllerWeakSelf;
                                controllerSelf->controller->add_AcceleratorKeyPressed(
                                    Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
                                        [acceleratorWeakSelf](ICoreWebView2Controller *, ICoreWebView2AcceleratorKeyPressedEventArgs *args) -> HRESULT {
                                            auto acceleratorSelf = acceleratorWeakSelf.lock();
                                            if (!acceleratorSelf || acceleratorSelf->shuttingDown.load() || !args) return S_OK;

                                            COREWEBVIEW2_KEY_EVENT_KIND keyEventKind = COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN;
                                            UINT virtualKey = 0;
                                            args->get_KeyEventKind(&keyEventKind);
                                            args->get_VirtualKey(&virtualKey);
                                            if (virtualKey == VK_F8 &&
                                                keyEventKind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN &&
                                                !(GetKeyState(VK_CONTROL) & 0x8000) &&
                                                !(GetKeyState(VK_MENU) & 0x8000) &&
                                                !(GetKeyState(VK_SHIFT) & 0x8000)) {
                                                args->put_Handled(TRUE);
                                                COREWEBVIEW2_PHYSICAL_KEY_STATUS physicalStatus{};
                                                args->get_PhysicalKeyStatus(&physicalStatus);
                                                if (!physicalStatus.WasKeyDown && acceleratorSelf->webView) {
                                                    acceleratorSelf->webView->ExecuteScript(
                                                        L"if(window.cinemaToggleDiagnostics){window.cinemaToggleDiagnostics();}", nullptr);
                                                }
                                                return S_OK;
                                            }
                                            if (
                                                virtualKey == VK_F11 &&
                                                (
                                                    keyEventKind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN ||
                                                    keyEventKind == COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN
                                                )
                                            ) {
                                                args->put_Handled(TRUE);
                                                acceleratorSelf->sendPlayerEvent("toggleFullscreen", 0.0);
                                            }
                                            return S_OK;
                                        }
                                    ).Get(),
                                    &controllerSelf->acceleratorToken
                                );

                                auto messageWeakSelf = controllerWeakSelf;
                                controllerSelf->webView->add_WebMessageReceived(
                                    Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                        [messageWeakSelf](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args) -> HRESULT {
                                            auto messageSelf = messageWeakSelf.lock();
                                            if (!messageSelf || messageSelf->shuttingDown.load() || !args) return S_OK;
                                            PWSTR messageJson = nullptr;
                                            if (SUCCEEDED(args->get_WebMessageAsJson(&messageJson)) && messageJson) {
                                                std::wstring payload(messageJson);
                                                CoTaskMemFree(messageJson);
                                                messageSelf->handleWebMessage(payload);
                                            }
                                            return S_OK;
                                        }
                                    ).Get(),
                                    &controllerSelf->messageToken
                                );
                                controllerSelf->layoutNativeSubviews(/*force=*/true);
                                std::wstring url = toWide(controlsUrl);
                                HRESULT navResult = controllerSelf->webView->Navigate(url.c_str());
                                if (FAILED(navResult)) {
                                    controllerSelf->scheduleWebViewRetry("Navigate", navResult);
                                    return S_OK;
                                }
                                controllerSelf->requestFocus();
                                return S_OK;
                            }
                        ).Get()
                    );
                    if (FAILED(controllerResult)) {
                        self->scheduleWebViewRetry("CreateController", controllerResult);
                    }
                    return S_OK;
                }
            ).Get()
        );
        if (FAILED(result)) {
            scheduleWebViewRetry("CreateEnvironment", result);
        }
    }

    void startMpv(
        const std::string &sourceUrl,
        const std::vector<std::string> &headerLines,
        bool playWhenReady,
        long long initialPositionMs,
        int decoderPriority,
        bool nvidiaRtxSuperResolutionEnabled
    ) {
        MpvApi &api = mpvApi();
        const bool useNvidiaVsr = nvidiaRtxSuperResolutionEnabled && decoderPriority != 2;
        bool fastProfile = !useNvidiaVsr && unifiedMemoryGpu();
        {
            std::lock_guard<std::mutex> lock(mpvMutex);
            // libmpv requires LC_NUMERIC=C: non-"C" locales that use comma
            // decimals make mpv_create fail. The JVM formats numbers through
            // java.util.Locale, so this C-level change does not affect Java.
            if (setlocale(LC_NUMERIC, "C") == nullptr) {
                throw std::runtime_error("setlocale(LC_NUMERIC, \"C\") failed.");
            }
            mpv = api.create();
            if (!mpv) {
                throw std::runtime_error("mpv_create failed.");
            }
            initialStartSeconds = initialPositionMs > 0 ? (double)initialPositionMs / 1000.0 : 0.0;

            setMpvOptionStringLocked("config", "no");
            setMpvOptionStringLocked("osc", "no");
            setMpvOptionStringLocked("input-default-bindings", "yes");
            setMpvOptionStringLocked("input-vo-keyboard", "no");
            setMpvOptionStringLocked("keep-open", "yes");
            setMpvOptionStringLocked("volume-max", "200");
            setMpvOptionStringLocked("vo", "gpu-next,gpu,");
            if (useNvidiaVsr) {
                setMpvOptionStringLocked("gpu-api", "d3d11");
                setMpvOptionStringLocked("hwdec", "d3d11va");
                setMpvOptionStringLocked("d3d11-adapter", "NVIDIA");
            } else {
                setMpvOptionStringLocked("gpu-api", "auto");
                setMpvOptionStringLocked("hwdec", "auto");
            }
            setMpvOptionStringLocked("hwdec-codecs", "all");

            if (useNvidiaVsr) {
                setMpvOptionStringLocked("vf", "d3d11vpp=scale=2:scaling-mode=nvidia");
            }
            setMpvOptionStringLocked("target-colorspace-hint", "yes");
            if (decoderPriority == 0) {
                setMpvOptionStringLocked("vd-lavc-software-fallback", "no");
            } else if (decoderPriority == 2) {
                setMpvOptionStringLocked("hwdec", "no");
                setMpvOptionStringLocked("vd-lavc-software-fallback", "yes");
            } else {
                setMpvOptionStringLocked("vd-lavc-software-fallback", "yes");
            }
            setMpvOptionStringLocked("vd-lavc-threads", "4");
            setMpvOptionStringLocked("tone-mapping", "bt.2390");
            setMpvOptionStringLocked("dither-depth", "auto");
            if (fastProfile) {
                setMpvOptionStringLocked("profile", "fast");
            } else {
                setMpvOptionStringLocked("deband", "yes");
                setMpvOptionStringLocked("scale", "spline36");
                setMpvOptionStringLocked("cscale", "spline36");
            }
            MEMORYSTATUSEX memoryStatus{};
            memoryStatus.dwLength = sizeof(memoryStatus);
            const bool hasMemoryStatus = GlobalMemoryStatusEx(&memoryStatus) != FALSE;
            const auto budget = cinema::playbackBudget(
                hasMemoryStatus ? memoryStatus.ullTotalPhys : 0,
                hasMemoryStatus ? memoryStatus.ullAvailPhys : 0
            );
            const auto forwardBytes = std::to_string(budget.forwardBytes);
            const auto backBytes = std::to_string(budget.backBytes);
            setMpvOptionStringLocked("demuxer-max-bytes", forwardBytes.c_str());
            setMpvOptionStringLocked("demuxer-max-back-bytes", backBytes.c_str());
            // Fill ahead independently of the short startup/rebuffer threshold.
            // Leave local files on mpv's automatic cache detection.
            setMpvOptionStringLocked("cache-secs", "60");
            setMpvOptionStringLocked("cache-pause-wait", "1");
            if (sourceUrl.rfind("https://", 0) == 0 || sourceUrl.rfind("http://", 0) == 0) {
                setMpvOptionStringLocked("network-timeout", "10");
            }
            setMpvOptionStringLocked("demuxer-seekable-cache", "yes");
            setMpvOptionStringLocked(
                "stream-lavf-o",
                "reconnect=1,reconnect_streamed=1,reconnect_on_network_error=1,reconnect_on_http_error=%23%408,429,500,502,503,504,reconnect_delay_max=15"
            );
            setMpvOptionStringLocked("hr-seek", "no");
            std::string shaderCacheDirectory = mpvShaderCacheDirectory();
            if (!shaderCacheDirectory.empty()) {
                setMpvOptionStringLocked("gpu-shader-cache-dir", shaderCacheDirectory.c_str());
            }

            int64_t wid = (int64_t)(uint32_t)(uintptr_t)containerHwnd;
            int widResult = api.setOption(mpv, "wid", MPV_FORMAT_INT64, &wid);
            if (widResult < 0) {
                throw std::runtime_error(std::string("mpv wid option failed: ") + api.errorText(widResult));
            }

            if (!headerLines.empty()) {
                std::string headers;
                for (size_t index = 0; index < headerLines.size(); index++) {
                    if (index > 0) headers.push_back(',');
                    // Escape backslashes and commas in header values
                    for (char c : headerLines[index]) {
                        if (c == '\\' || c == ',') headers.push_back('\\');
                        headers.push_back(c);
                    }
                }
                setMpvOptionStringLocked("http-header-fields", headers.c_str());
            }

            int initResult = api.initialize(mpv);
            if (initResult < 0) {
                throw std::runtime_error(std::string("mpv_initialize failed: ") + api.errorText(initResult));
            }

            // Observe cue & track/state changes without blocking caller threads.
            api.observeProperty(mpv, 81, "secondary-sub-text", MPV_FORMAT_NONE);
            api.observeProperty(mpv, 82, "track-list/count", MPV_FORMAT_NONE);
            api.observeProperty(mpv, 83, "aid", MPV_FORMAT_NONE);
            api.observeProperty(mpv, 84, "sid", MPV_FORMAT_NONE);
            api.observeProperty(mpv, 85, "pause", MPV_FORMAT_NONE);
            api.observeProperty(mpv, 86, "eof-reached", MPV_FORMAT_NONE);
            api.setPropertyString(mpv, "secondary-sub-visibility", "no");
            int pauseFlag = playWhenReady ? 0 : 1;
            api.setProperty(mpv, "pause", MPV_FORMAT_FLAG, &pauseFlag);
            cachedPaused.store(!playWhenReady);
            std::vector<const char *> loadCommand = {"loadfile", sourceUrl.c_str()};
            std::string loadOptions;
            if (initialPositionMs > 0) {
                char startBuffer[64];
                std::snprintf(startBuffer, sizeof(startBuffer), "start=%.3f", (double)initialPositionMs / 1000.0);
                loadOptions = startBuffer;
                loadCommand.push_back("replace");
                loadCommand.push_back("-1");
                loadCommand.push_back(loadOptions.c_str());
            }
            loadCommand.push_back(nullptr);

            int commandResult = api.command(mpv, loadCommand.data());
            if (commandResult < 0) {
                throw std::runtime_error(std::string("mpv loadfile failed: ") + api.errorText(commandResult));
            }
        }

        postSmtcPlaybackStatus(!playWhenReady);
        auto self = shared_from_this();
        eventThread = std::thread([self]() { self->drainMpvEvents(); });
    }

    void layoutNativeSubviews(bool force = false) {
        if (!hostHwnd || !IsWindow(hostHwnd)) {
            return;
        }
        RECT bounds = {};
        HWND rootWindow = GetAncestor(hostHwnd, GA_ROOT);
        if (rootWindow && IsWindow(rootWindow) && GetPropW(rootWindow, L"NuvioPipOldProc")) {
            GetClientRect(rootWindow, &bounds);
            LONG rw = std::max<LONG>(1, bounds.right - bounds.left);
            LONG rh = std::max<LONG>(1, bounds.bottom - bounds.top);
            if (force || rw != lastLayoutWidth || rh != lastLayoutHeight) {
                SetWindowPos(hostHwnd, nullptr, 0, 0, rw, rh,
                             SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS | SWP_ASYNCWINDOWPOS);
            }
        } else {
            GetClientRect(hostHwnd, &bounds);
        }
        LONG width = std::max<LONG>(1, bounds.right - bounds.left);
        LONG height = std::max<LONG>(1, bounds.bottom - bounds.top);
        const bool hasController = controller != nullptr;
        if (!force && hasInitialContainerLayout &&
            width == lastLayoutWidth && height == lastLayoutHeight &&
            hasController == lastLayoutHasController) {
            return;
        }
        lastLayoutWidth = width;
        lastLayoutHeight = height;
        lastLayoutHasController = hasController;
        if (containerHwnd) {
            if (!hasInitialContainerLayout) {
                SetWindowPos(containerHwnd, HWND_TOP, 0, 0, width, height,
                             SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOCOPYBITS | SWP_ASYNCWINDOWPOS);
            } else {
                SetWindowPos(containerHwnd, nullptr, 0, 0, width, height,
                             SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS | SWP_ASYNCWINDOWPOS);
            }
            hasInitialContainerLayout = true;
        }
        if (controller) {
            RECT webBounds = {0, 0, width, height};
            controller->put_Bounds(webBounds);
            controller->put_IsVisible(TRUE);
        }
        if (containerHwnd && controller) {
            HWND mpvChild = FindWindowExW(containerHwnd, nullptr, L"mpv", nullptr);
            if (mpvChild) {
                SetWindowPos(
                    mpvChild, HWND_BOTTOM, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS
                );
            }
        }
    }

    void focusNativeControls() {
        if (shuttingDown.load() || !hostHwnd || !IsWindow(hostHwnd) || !containerHwnd || !IsWindow(containerHwnd)) {
            return;
        }
        HWND rootWindow = GetAncestor(hostHwnd, GA_ROOT);
        if (!rootWindow || GetForegroundWindow() != rootWindow) {
            return;
        }
        HWND focused = GetFocus();
        const bool alreadyFocused = focused && (focused == containerHwnd || IsChild(containerHwnd, focused));
        if (!alreadyFocused) {
            if (controller) {
                controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
            } else {
                SetFocus(containerHwnd);
            }
        }
        if (webView && controlsWebReady.load()) {
            webView->ExecuteScript(
                L"(function(){var root=document.getElementById('playerRoot');"
                L"if(root){root.focus({preventScroll:true});}})()",
                nullptr
            );
        }
    }

    void flushPendingControlsJsonIfReady() {
        if (!webView || !controlsWebReady.load()) {
            return;
        }
        std::string controlsJson;
        {
            std::lock_guard<std::mutex> lock(controlsMutex);
            controlsJson = pendingControlsJson;
            pendingControlsJson.clear();
        }
        if (controlsJson.empty()) return;
        std::wstring script =
            L"(function(){if(!window.playerControls)return 'missing';window.playerControls(JSON.parse(" +
            javaScriptStringLiteral(controlsJson) +
            L"));return 'applied';})()";
        webView->ExecuteScript(script.c_str(), nullptr);
    }

    void syncControls() {
        controlsSampleRequested.store(true);
    }

    // Called only by the MPV event worker, never the WebView message pump.
    void collectControlsSnapshot() {
        double duration = std::max(finiteOr(doubleProperty("duration", 0.0), 0.0), 0.0);
        double position = std::max(finiteOr(doubleProperty("time-pos", 0.0), 0.0), 0.0);
        double bufferedPosition = std::max(finiteOr((double)(bufferedPositionMs() / 1000.0), 0.0), 0.0);
        double volumeLevel = std::max(0.0, std::min(kMaxVolumePercent, doubleProperty("volume", 100.0))) / 100.0;
        cachedVolume.store(volumeLevel);
        bool paused = flagProperty("pause", true);
        cachedPaused.store(paused);
        bool loading = isLoading();
        std::string audioTracks;
        std::string subtitleTracks;
        {
            std::lock_guard<std::mutex> lock(mpvMutex);
            audioTracks = tracksJsonForTypeLocked("audio");
            subtitleTracks = tracksJsonForTypeLocked("sub");
        }
        {
            std::lock_guard<std::mutex> cacheLock(trackCacheMutex);
            cachedAudioTracksJson = audioTracks;
            cachedSubtitleTracksJson = subtitleTracks;
        }
        postSmtcPlaybackStatus(paused);

        long long primaryId = int64Property("sid", -1);
        long long secondaryId = int64Property("secondary-sid", -1);
        if (secondaryId >= 0 && secondaryId == primaryId) {
            setStringProperty("secondary-sid", "no");
            secondaryId = -1;
            secondaryError = "Secondary turned off because this track is now Primary.";
        }
        std::string externalSecondaryLabel;
        if (secondaryId >= 0) {
            std::lock_guard<std::mutex> lock(secondaryExternalMutex);
            if (secondaryExternalTrackIds.count(secondaryId) > 0) {
                externalSecondaryLabel = secondaryExternalLabel;
            }
        }
        std::string secondaryText = secondaryId >= 0 ? stringProperty("secondary-sub-text", "") : "";
        const double secondaryDelaySec = finiteOr(doubleProperty("secondary-sub-delay", 0.0), 0.0);
        const double audioDelaySec = finiteOr(doubleProperty("audio-delay", 0.0), 0.0);
        std::string snapshotAvStatus;
        uint64_t snapshotAvStatusSeq = 0;
        {
            std::lock_guard<std::mutex> lock(avStatusMutex);
            snapshotAvStatus = avStatus;
            snapshotAvStatusSeq = avStatusSeq;
        }
        std::ostringstream script;
        script.imbue(std::locale::classic());
        script << "window.playerUpdate({secondarySupported:true,secondaryId:" << secondaryId
               << ",primarySubtitleId:" << primaryId
               << ",secondaryText:\"" << jsonEscape(secondaryText) << "\""
               << ",secondaryExternalLabel:\"" << jsonEscape(externalSecondaryLabel) << "\""
               << ",secondaryError:\"" << jsonEscape(secondaryError) << "\""
               << ",secondaryPreferences:\"" << jsonEscape(secondaryPreferences) << "\""
               << ",secondaryDelayMs:" << (long long)std::llround(secondaryDelaySec * 1000.0)
               << ",duration:" << duration
               << ",position:" << position
               << ",bufferedPosition:" << bufferedPosition
               << ",videoWidth:" << int64Property("width", 0)
               << ",videoHeight:" << int64Property("height", 0)
               << ",droppedFrames:" << int64Property("frame-drop-count", -1)
               << ",decoderDroppedFrames:" << int64Property("decoder-frame-drop-count", -1)
               << ",hardwareDecoder:\"" << jsonEscape(stringProperty("hwdec-current", "Unknown")) << "\""
               << ",videoCodec:\"" << jsonEscape(stringProperty("video-codec", "Unknown")) << "\""
               << ",volumeLevel:" << volumeLevel
               << ",paused:" << (paused ? "true" : "false")
               << ",loading:" << (loading ? "true" : "false")
               << ",audioTracks:" << audioTracks
               << ",subtitleTracks:" << subtitleTracks
               << ",avSupported:true"
               << ",brightness:" << int64Property("brightness", 0)
               << ",contrast:" << int64Property("contrast", 0)
               << ",saturation:" << int64Property("saturation", 0)
               << ",gamma:" << int64Property("gamma", 0)
               << ",deband:" << (flagProperty("deband", false) ? "true" : "false")
               << ",toneMapping:\"" << jsonEscape(stringProperty("tone-mapping", "bt.2390")) << "\""
               << ",audioDelayMs:" << (long long)std::llround(audioDelaySec * 1000.0)
               << ",audioProfile:\"" << jsonEscape(audioProfile) << "\""
               << ",shaderPreset:\"" << jsonEscape(shaderPreset) << "\""
               << ",abLoopA:\"" << jsonEscape(stringProperty("ab-loop-a", "no")) << "\""
               << ",abLoopB:\"" << jsonEscape(stringProperty("ab-loop-b", "no")) << "\""
               << ",avStatus:\"" << jsonEscape(snapshotAvStatus) << "\""
               << ",avStatusSeq:" << snapshotAvStatusSeq
               << "})";
        std::wstring wideScript = toWide(script.str());
        auto weakSelf = weak_from_this();
        postUiTask([weakSelf, wideScript]() {
            auto self = weakSelf.lock();
            if (!self) return;
            self->controlsSamplePending.store(false);
            if (self->shuttingDown.load() || !self->webView) return;
            if (self->controlsScriptInFlight) {
                self->controlsSampleRequested.store(true);
                return;
            }
            self->controlsScriptInFlight = true;
            HRESULT result = self->webView->ExecuteScript(wideScript.c_str(),
                Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                    [weakSelf](HRESULT, LPCWSTR) -> HRESULT {
                        if (auto owner = weakSelf.lock()) {
                            owner->controlsScriptInFlight = false;
                            if (owner->controlsSampleRequested.load() && !owner->shuttingDown.load()) {
                                owner->wakeupMpv();
                            }
                        }
                        return S_OK;
                    }).Get());
            if (FAILED(result)) self->controlsScriptInFlight = false;
        });
    }

    void handleWebMessage(const std::wstring &messageJson) {
        std::string type = extractJsonString(messageJson, L"type");
        if (type.empty()) return;
        double value = extractJsonNumber(messageJson, L"value", 0.0);

        if (type == "secondarySubtitle") {
            enqueueSecondary(extractJsonString(messageJson, L"action"), extractJsonString(messageJson, L"payload"), value);
            return;
        }
        if (type == "cinemaAv") {
            enqueueAv(extractJsonString(messageJson, L"action"), extractJsonString(messageJson, L"payload"), value);
            return;
        }
        if (type == "controlsReady") {
            webViewRetryAttempt = 0;
            webViewStarting = false;
            enqueueSecondary("restore", "", 0);
            controlsWebReady.store(true);
            flushPendingControlsJsonIfReady();
            requestFocus();
            syncControls();
            return;
        }
        if (type == "selectSubtitleTrack") {
            selectSubtitleTrackId((int)std::llround(value));
            return;
        }
        if (type == "setPlaybackState" || type == "setPlaybackStateQuiet") {
            bool shouldPlay = value >= 0.5;
            cachedPaused.store(!shouldPlay);
            postSmtcPlaybackStatus(!shouldPlay);
            auto weakSelf = weak_from_this();
            enqueueMpvTask([weakSelf, shouldPlay]() {
                auto self = weakSelf.lock();
                if (!self) return;
                if (shouldPlay && self->flagProperty("eof-reached", false)) {
                    std::lock_guard<std::mutex> lock(self->mpvMutex);
                    if (self->mpv) {
                        const char *cmd[] = {"seek", "0.000000", "absolute+keyframes", nullptr};
                        mpvApi().command(self->mpv, cmd);
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(self->mpvMutex);
                    if (self->mpv) {
                        int flag = shouldPlay ? 0 : 1;
                        mpvApi().setProperty(self->mpv, "pause", MPV_FORMAT_FLAG, &flag);
                    }
                }
                self->controlsSampleRequested.store(true);
            });
            sendPlayerEvent(type, value);
            return;
        }
        if (type == "dragWindow") {
            beginWindowDrag();
            return;
        }
        if (type == "resizeWindow") {
            int hitTest = (int)std::llround(value);
            if (hitTest >= 10 && hitTest <= 17) {
                beginWindowResize(hitTest);
            }
            return;
        }
        sendPlayerEvent(type, value);
    }

    static std::wstring unescapeJsonStringRange(const std::wstring &json, size_t quotePos, size_t *endQuoteOut) {
        std::wstring result;
        bool escaping = false;
        for (size_t index = quotePos + 1; index < json.size(); index++) {
            wchar_t ch = json[index];
            if (escaping) {
                switch (ch) {
                    case L'"': result.push_back(L'"'); break;
                    case L'\\': result.push_back(L'\\'); break;
                    case L'/': result.push_back(L'/'); break;
                    case L'b': result.push_back(L'\b'); break;
                    case L'f': result.push_back(L'\f'); break;
                    case L'n': result.push_back(L'\n'); break;
                    case L'r': result.push_back(L'\r'); break;
                    case L't': result.push_back(L'\t'); break;
                    case L'u':
                        if (index + 4 < json.size() &&
                            std::iswxdigit(json[index + 1]) && std::iswxdigit(json[index + 2]) &&
                            std::iswxdigit(json[index + 3]) && std::iswxdigit(json[index + 4])) {
                            unsigned int codeUnit = 0;
                            for (size_t h = 1; h <= 4; h++) {
                                wchar_t hx = json[index + h];
                                codeUnit <<= 4;
                                if (hx >= L'0' && hx <= L'9') codeUnit |= (unsigned int)(hx - L'0');
                                else if (hx >= L'a' && hx <= L'f') codeUnit |= (unsigned int)(hx - L'a' + 10);
                                else if (hx >= L'A' && hx <= L'F') codeUnit |= (unsigned int)(hx - L'A' + 10);
                            }
                            result.push_back((wchar_t)codeUnit);
                            index += 4;
                        } else {
                            result.push_back(L'u');
                        }
                        break;
                    default: result.push_back(ch); break;
                }
                escaping = false;
                continue;
            }
            if (ch == L'\\') {
                escaping = true;
                continue;
            }
            if (ch == L'"') {
                if (endQuoteOut) *endQuoteOut = index;
                return result;
            }
            result.push_back(ch);
        }
        if (endQuoteOut) *endQuoteOut = json.size();
        return result;
    }

    static size_t findJsonFieldColon(const std::wstring &json, const std::wstring &field) {
        int braceDepth = 0;
        int bracketDepth = 0;
        for (size_t index = 0; index < json.size(); index++) {
            wchar_t ch = json[index];
            if (ch == L'{') {
                braceDepth++;
            } else if (ch == L'}') {
                if (braceDepth > 0) braceDepth--;
            } else if (ch == L'[') {
                bracketDepth++;
            } else if (ch == L']') {
                if (bracketDepth > 0) bracketDepth--;
            } else if (ch == L'"') {
                size_t endQuote = index;
                std::wstring text = unescapeJsonStringRange(json, index, &endQuote);
                index = endQuote;
                if (braceDepth == 1 && bracketDepth == 0 && text == field) {
                    size_t next = json.find_first_not_of(L" \t\r\n", endQuote + 1);
                    if (next != std::wstring::npos && json[next] == L':') {
                        return next;
                    }
                }
            }
        }
        return std::wstring::npos;
    }

    static std::string extractJsonString(const std::wstring &json, const std::wstring &field) {
        size_t colon = findJsonFieldColon(json, field);
        if (colon == std::wstring::npos) return std::string();
        size_t start = json.find_first_not_of(L" \t\r\n", colon + 1);
        if (start == std::wstring::npos || json[start] != L'"') return std::string();
        size_t endQuote = start;
        return toUtf8(unescapeJsonStringRange(json, start, &endQuote));
    }

    static double extractJsonNumber(const std::wstring &json, const std::wstring &field, double fallback) {
        size_t colon = findJsonFieldColon(json, field);
        if (colon == std::wstring::npos) return fallback;
        size_t start = json.find_first_not_of(L" \t\r\n", colon + 1);
        if (start == std::wstring::npos) return fallback;
        size_t end = start;
        while (end < json.size()) {
            wchar_t ch = json[end];
            if (!(std::iswdigit(ch) || ch == L'-' || ch == L'+' || ch == L'.' || ch == L'e' || ch == L'E')) {
                break;
            }
            end++;
        }
        if (end <= start) return fallback;
        try {
            return std::stod(json.substr(start, end - start));
        } catch (...) {
            return fallback;
        }
    }

    void drainMpvEvents() {
        JavaVM *vm = javaVm;
        bool attachedJvm = false;
        if (vm) {
            JNIEnv *env = nullptr;
            if (vm->GetEnv((void **)&env, JNI_VERSION_1_6) == JNI_EDETACHED) {
                if (vm->AttachCurrentThreadAsDaemon((void **)&env, nullptr) == JNI_OK) {
                    attachedJvm = true;
                }
            }
        }

        while (!stopping.load()) {
            runMpvTasks();
            runSecondaryCommands();
            runAvCommands();
            if (controlsSampleRequested.load() && !controlsSamplePending.exchange(true)) {
                controlsSampleRequested.store(false);
                collectControlsSnapshot();
            }
            mpv_handle *current = nullptr;
            {
                std::lock_guard<std::mutex> lock(mpvMutex);
                current = mpv;
            }
            if (!current) {
                break;
            }

            const double waitTimeout = hasPendingMpvWork() ? 0.0 : 0.05;
            mpv_event *event = mpvApi().waitEvent(current, waitTimeout);
            if (!event) continue;
            if ((int)event->event_id == 22 || (int)event->event_id == 8) {
                controlsSampleRequested.store(true); // MPV_EVENT_PROPERTY_CHANGE or MPV_EVENT_FILE_LOADED
            }
            if (event->event_id == MPV_EVENT_SHUTDOWN) {
                break;
            }
        }

        if (attachedJvm && vm) {
            vm->DetachCurrentThread();
        }
    }

    JNIEnv *jniEnvDidAttach(bool *didAttach) {
        if (didAttach) *didAttach = false;
        if (!javaVm) return nullptr;
        JNIEnv *env = nullptr;
        jint status = javaVm->GetEnv((void **)&env, JNI_VERSION_1_6);
        if (status == JNI_OK) return env;
        if (status != JNI_EDETACHED) return nullptr;
        if (javaVm->AttachCurrentThread((void **)&env, nullptr) != JNI_OK) {
            return nullptr;
        }
        if (didAttach) *didAttach = true;
        return env;
    }

    void sendPlayerEvent(const std::string &type, double value) {
        if (shuttingDown.load() || !eventSink || !eventMethod) return;
        bool didAttach = false;
        JNIEnv *env = jniEnvDidAttach(&didAttach);
        if (!env) return;

        jstring eventType = newJavaStringUtf8(env, type);
        env->CallVoidMethod(eventSink, eventMethod, eventType, (jdouble)value);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
        }
        if (eventType) {
            env->DeleteLocalRef(eventType);
        }
        if (didAttach) {
            javaVm->DetachCurrentThread();
        }
    }

    void setMpvOptionStringLocked(const char *name, const char *value) {
        const int result = mpvApi().setOptionString(mpv, name, value);
        if (result < 0) {
            // Option values may include authorization headers: log only the name.
            std::fprintf(stderr, "[NuvioCinema] MPV option %s: %s\n", name, mpvApi().errorText(result).c_str());
        }
    }

    double doublePropertyLocked(const char *name, double fallback) const {
        if (!mpv) return fallback;
        double value = fallback;
        int result = mpvApi().getProperty(mpv, name, MPV_FORMAT_DOUBLE, &value);
        if (result < 0) {
            return fallback;
        }
        return value;
    }

    long long int64PropertyLocked(const char *name, long long fallback) const {
        if (!mpv) return fallback;
        int64_t value = fallback;
        int result = mpvApi().getProperty(mpv, name, MPV_FORMAT_INT64, &value);
        if (result < 0) {
            return fallback;
        }
        return value;
    }

    bool flagPropertyLocked(const char *name, bool fallback) const {
        if (!mpv) return fallback;
        int flag = fallback ? 1 : 0;
        int result = mpvApi().getProperty(mpv, name, MPV_FORMAT_FLAG, &flag);
        if (result < 0) {
            return fallback;
        }
        return flag != 0;
    }

    std::string stringPropertyLocked(const char *name, const std::string &fallback) const {
        if (!mpv) return fallback;
        char *value = nullptr;
        int propertyResult = mpvApi().getProperty(mpv, name, MPV_FORMAT_STRING, &value);
        if (propertyResult < 0 || !value) {
            return fallback;
        }
        std::string result(value);
        mpvApi().freeValue(value);
        return result;
    }

    double doubleProperty(const char *name, double fallback) {
        std::lock_guard<std::mutex> lock(mpvMutex);
        return doublePropertyLocked(name, fallback);
    }

    long long int64Property(const char *name, long long fallback) {
        std::lock_guard<std::mutex> lock(mpvMutex);
        return int64PropertyLocked(name, fallback);
    }

    bool flagProperty(const char *name, bool fallback) {
        std::lock_guard<std::mutex> lock(mpvMutex);
        return flagPropertyLocked(name, fallback);
    }

    std::string stringProperty(const char *name, const std::string &fallback) {
        std::lock_guard<std::mutex> lock(mpvMutex);
        return stringPropertyLocked(name, fallback);
    }

    int setStringPropertyResult(const char *name, const std::string &value) {
        std::lock_guard<std::mutex> lock(mpvMutex);
        if (!mpv) return -1;
        return mpvApi().setPropertyString(mpv, name, value.c_str());
    }

    void setStringProperty(const char *name, const std::string &value) {
        setStringPropertyResult(name, value);
    }

    int commandResult(const std::vector<std::string> &args) {
        if (args.empty()) return -1;
        std::lock_guard<std::mutex> lock(mpvMutex);
        if (!mpv) return -1;
        std::vector<const char *> cargs;
        cargs.reserve(args.size() + 1);
        for (const std::string &arg : args) {
            cargs.push_back(arg.c_str());
        }
        cargs.push_back(nullptr);
        return mpvApi().command(mpv, cargs.data());
    }

    void command(const std::vector<std::string> &args) {
        commandResult(args);
    }

    double rawPositionSeconds() {
        double position = doubleProperty("time-pos", 0.0);
        return std::isfinite(position) ? std::max(position, 0.0) : 0.0;
    }

    double effectiveCachePositionSeconds() {
        double position = rawPositionSeconds();
        if (initialStartSeconds > 0.0 && position + 5.0 < initialStartSeconds) {
            return initialStartSeconds;
        }
        return position;
    }

    double cacheAheadSeconds() {
        double effectivePosition = effectiveCachePositionSeconds();
        double cacheTime = doubleProperty("demuxer-cache-time", 0.0);
        if (std::isfinite(cacheTime) && cacheTime > 0.0) {
            if (cacheTime >= effectivePosition - 5.0) {
                return std::max(cacheTime - effectivePosition, 0.0);
            }
            double rawPosition = rawPositionSeconds();
            return std::max(cacheTime - rawPosition, 0.0);
        }

        double cacheDuration = doubleProperty("demuxer-cache-duration", 0.0);
        if (std::isfinite(cacheDuration) && cacheDuration > 0.0) {
            return cacheDuration;
        }
        return 0.0;
    }

    void removeExternalSubtitleTracks() {
        long long count = int64Property("track-list/count", 0);
        if (count <= 0) return;
        for (long long index = count - 1; index >= 0; index--) {
            std::string prefix = "track-list/" + std::to_string(index);
            std::string type = stringProperty((prefix + "/type").c_str(), "");
            bool external = flagProperty((prefix + "/external").c_str(), false);
            if (type == "sub" && external) {
                long long trackId = int64Property((prefix + "/id").c_str(), -1);
                if (trackId >= 0 && trackId != int64Property("secondary-sid", -1)) {
                    command({"sub-remove", std::to_string(trackId)});
                }
            }
        }
    }

    std::string tracksJsonForTypeLocked(const std::string &wantedType) {
        if (!mpv) return "[]";
        std::unordered_set<long long> excludedIds;
        if (wantedType == "sub") {
            std::lock_guard<std::mutex> lock(secondaryExternalMutex);
            excludedIds = secondaryExternalTrackIds;
        }
        long long count = int64PropertyLocked("track-list/count", 0);
        std::ostringstream json;
        json << "[";
        int logicalIndex = 0;
        bool first = true;
        for (long long index = 0; index < count; index++) {
            std::string prefix = "track-list/" + std::to_string(index);
            std::string type = stringPropertyLocked((prefix + "/type").c_str(), "");
            if (type != wantedType) continue;

            long long trackId = int64PropertyLocked((prefix + "/id").c_str(), logicalIndex + 1);
            if (wantedType == "sub" && excludedIds.count(trackId) > 0) continue;
            std::string title = trackStringAtIndexLocked(index, "title");
            std::string language = trackStringAtIndexLocked(index, "lang");
            std::string codec = trackStringAtIndexLocked(index, "codec");
            std::string decoderDescription = trackStringAtIndexLocked(index, "decoder-desc");
            std::string channels = trackStringAtIndexLocked(index, "demux-channels");
            long long channelCount = int64PropertyLocked((prefix + "/demux-channel-count").c_str(), 0);
            // mpv marks secondary tracks selected too. The shared app model means Primary only.
            bool selected = wantedType == "sub" ? trackId == int64PropertyLocked("sid", -1)
                : flagPropertyLocked((prefix + "/selected").c_str(), false);
            bool forced = flagPropertyLocked((prefix + "/forced").c_str(), false);
            std::string label = formatTrackTitle(type, logicalIndex, title, language, codec, decoderDescription, channels, (int)channelCount);

            if (!first) json << ",";
            first = false;
            json << "{"
                 << "\"index\":" << logicalIndex << ","
                 << "\"id\":\"" << jsonEscape(std::to_string(trackId)) << "\","
                 << "\"label\":\"" << jsonEscape(label) << "\","
                 << "\"language\":\"" << jsonEscape(language) << "\","
                 << "\"codec\":\"" << jsonEscape(codec) << "\","
                 << "\"selected\":" << (selected ? "true" : "false") << ","
                 << "\"forced\":" << (forced ? "true" : "false")
                 << "}";
            logicalIndex++;
        }
        json << "]";
        return json.str();
    }

    std::string trackStringAtIndex(long long index, const std::string &field) {
        return trim(stringProperty(("track-list/" + std::to_string(index) + "/" + field).c_str(), ""));
    }

    std::string trackStringAtIndexLocked(long long index, const std::string &field) const {
        return trim(stringPropertyLocked(("track-list/" + std::to_string(index) + "/" + field).c_str(), ""));
    }

    std::string formatTrackTitle(
        const std::string &type,
        int index,
        const std::string &title,
        const std::string &language,
        const std::string &codec,
        const std::string &decoderDescription,
        const std::string &channels,
        int channelCount
    ) {
        std::string base = !trim(title).empty()
            ? trim(title)
            : (!trim(language).empty()
                ? trim(language)
                : (type == "sub" ? "Subtitle " + std::to_string(index + 1) : "Track " + std::to_string(index + 1)));
        std::string codecName = codecDisplayName(codec);
        if (codecName.empty()) codecName = codecDisplayName(decoderDescription);
        std::string channelName = type == "audio" ? channelLayoutName(channels, channelCount) : "";

        std::vector<std::string> details;
        for (const std::string &detail : {channelName, codecName}) {
            if (!detail.empty() && !containsCaseInsensitive(base, detail)) {
                details.push_back(detail);
            }
        }
        if (details.empty()) return base;
        std::string suffix;
        for (size_t detailIndex = 0; detailIndex < details.size(); detailIndex++) {
            if (detailIndex > 0) suffix += ", ";
            suffix += details[detailIndex];
        }
        return base + " (" + suffix + ")";
    }

    std::string channelLayoutName(const std::string &channels, int channelCount) {
        std::string normalized = trim(channels);
        if (!normalized.empty() && lowerCopy(normalized) != "unknown") {
            std::string lower = lowerCopy(normalized);
            if (lower == "mono") return "Mono";
            if (lower == "stereo") return "Stereo";
            return normalized;
        }
        switch (channelCount) {
            case 1: return "Mono";
            case 2: return "Stereo";
            case 6: return "5.1";
            case 8: return "7.1";
            default: return channelCount > 0 ? std::to_string(channelCount) + "ch" : "";
        }
    }

    std::string codecDisplayName(const std::string &value) {
        std::string raw = trim(value);
        if (raw.empty()) return "";
        std::string codec = lowerCopy(raw);
        if (codec.find("eac3") != std::string::npos || codec.find("e-ac-3") != std::string::npos || codec.find("e ac-3") != std::string::npos) {
            return codec.find("joc") != std::string::npos || codec.find("atmos") != std::string::npos ? "E-AC-3-JOC" : "E-AC-3";
        }
        if (codec.find("truehd") != std::string::npos || codec.find("true hd") != std::string::npos) return "TrueHD";
        if (codec.find("ac3") != std::string::npos || codec.find("ac-3") != std::string::npos) return "AC-3";
        if (codec.find("dts-hd") != std::string::npos || codec.find("dtshd") != std::string::npos || codec.find("dts hd") != std::string::npos) return "DTS-HD";
        if (codec.find("dts") != std::string::npos || codec == "dca") return "DTS";
        if (codec.find("aac") != std::string::npos) return "AAC";
        if (codec.find("mp3") != std::string::npos || codec.find("mpeg audio") != std::string::npos) return "MP3";
        if (codec.find("mp2") != std::string::npos) return "MP2";
        if (codec.find("opus") != std::string::npos) return "Opus";
        if (codec.find("vorbis") != std::string::npos) return "Vorbis";
        if (codec.find("flac") != std::string::npos) return "FLAC";
        if (codec.find("alac") != std::string::npos) return "ALAC";
        if (codec.find("pcm") != std::string::npos || codec.find("wav") != std::string::npos) return "WAV";
        if (codec.find("pgs") != std::string::npos || codec.find("hdmv") != std::string::npos) return "PGS";
        if (codec.find("subrip") != std::string::npos || codec == "srt") return "SRT";
        if (codec.find("ass") != std::string::npos || codec.find("ssa") != std::string::npos) return "SSA";
        if (codec.find("webvtt") != std::string::npos || codec == "vtt") return "VTT";
        if (codec.find("ttml") != std::string::npos) return "TTML";
        if (codec.find("mov_text") != std::string::npos || codec.find("tx3g") != std::string::npos) return "TX3G";
        if (codec.find("dvb") != std::string::npos) return "DVB";
        return raw;
    }
};

LRESULT CALLBACK messageWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto *create = reinterpret_cast<CREATESTRUCTW *>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return TRUE;
    }
    auto *player = reinterpret_cast<WindowsMpvWebPlayer *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message) {
        case WM_NUVIO_TASK:
            if (player) player->processUiTasks();
            return 0;
        case WM_TIMER:
            if (player && wParam == NUVIO_TIMER_ID) {
                player->onTimer();
                return 0;
            }
            if (player && wParam == NUVIO_WEBVIEW_RETRY_TIMER_ID) {
                player->onWebViewRetryTimer();
                return 0;
            }
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
        default:
            return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

LRESULT CALLBACK smtcWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto *create = reinterpret_cast<CREATESTRUCTW *>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return TRUE;
    }
    auto *player = reinterpret_cast<WindowsMpvWebPlayer *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message) {
        case WM_NUVIO_SMTC_TASK:
            if (player) player->processSmtcTasks();
            return 0;
        case WM_NUVIO_SMTC_QUIT:
            DestroyWindow(hwnd);
            PostQuitMessage(0);
            return 0;
        case WM_NCDESTROY:
            if (player) player->smtcHwnd.store(nullptr);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
        default:
            return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

LRESULT CALLBACK containerWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto *create = reinterpret_cast<CREATESTRUCTW *>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return TRUE;
    }
    auto *player = reinterpret_cast<WindowsMpvWebPlayer *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message) {
        case WM_MOUSEACTIVATE:
            if (player && !player->controlsWebReady.load()) {
                SetFocus(hwnd);
                return MA_ACTIVATE;
            }
            return DefWindowProcW(hwnd, message, wParam, lParam);
        case WM_LBUTTONDOWN:
            if (player && !player->controlsWebReady.load()) {
                SetFocus(hwnd);
                return 0;
            }
            return DefWindowProcW(hwnd, message, wParam, lParam);
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (wParam == VK_F11) {
                if (player) player->sendPlayerEvent("toggleFullscreen", 0.0);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                if (player) player->sendPlayerEvent("back", 0.0);
                return 0;
            }
            if (wParam == VK_SPACE) {
                if (player) player->sendPlayerEvent("keyboardToggle", 0.0);
                return 0;
            }
            if (wParam == VK_LEFT) {
                if (player) player->sendPlayerEvent("keyboardSeekBack", 0.0);
                return 0;
            }
            if (wParam == VK_RIGHT) {
                if (player) player->sendPlayerEvent("keyboardSeekForward", 0.0);
                return 0;
            }
            return DefWindowProcW(hwnd, message, wParam, lParam);
        case WM_LBUTTONDBLCLK:
            if (player) player->sendPlayerEvent("toggleFullscreen", 0.0);
            return 0;
        case WM_SIZE: {
            LONG w = LOWORD(lParam);
            LONG h = HIWORD(lParam);
            if (player && w > 0 && h > 0) {
                player->layoutNativeSubviewsAsync();
            }
            return 0;
        }
        case WM_ERASEBKGND: {
            RECT rect = {};
            GetClientRect(hwnd, &rect);
            FillRect((HDC)wParam, &rect, (HBRUSH)GetStockObject(BLACK_BRUSH));
            return 1;
        }
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
        default:
            return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

std::mutex gPlayersMutex;
std::atomic<jlong> gNextPlayerHandle{1};
std::unordered_map<jlong, std::shared_ptr<WindowsMpvWebPlayer>> gPlayers;

jlong registerPlayerHandle(const std::shared_ptr<WindowsMpvWebPlayer> &player) {
    if (!player) return 0;
    const jlong handle = gNextPlayerHandle.fetch_add(1);
    std::lock_guard<std::mutex> lock(gPlayersMutex);
    gPlayers.emplace(handle, player);
    return handle;
}

std::shared_ptr<WindowsMpvWebPlayer> playerFromHandle(jlong handle) {
    if (handle <= 0) return nullptr;
    std::lock_guard<std::mutex> lock(gPlayersMutex);
    auto it = gPlayers.find(handle);
    return it != gPlayers.end() ? it->second : nullptr;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        gModule = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_create(
    JNIEnv *env,
    jobject,
    jlong hostViewPtr,
    jstring sourceUrl,
    jobjectArray headerLines,
    jboolean playWhenReady,
    jlong initialPositionMs,
    jstring controlsPageUrl,
    jint decoderPriority,
    jboolean nvidiaRtxSuperResolutionEnabled,
    jobject eventSink
) {
    HWND hostHwnd = (HWND)(intptr_t)hostViewPtr;
    std::string sourceUrlText = jstringToUtf8(env, sourceUrl);
    std::vector<std::string> headerLineValues = jstringArrayToVector(env, headerLines);
    std::string controlsPageUrlText = jstringToUtf8(env, controlsPageUrl);
    JavaVM *javaVm = nullptr;
    env->GetJavaVM(&javaVm);

    jobject eventSinkRef = nullptr;
    jmethodID eventMethod = nullptr;
    if (eventSink) {
        eventSinkRef = env->NewGlobalRef(eventSink);
        jclass eventSinkClass = env->GetObjectClass(eventSink);
        eventMethod = env->GetMethodID(eventSinkClass, "onPlayerEvent", "(Ljava/lang/String;D)V");
        env->DeleteLocalRef(eventSinkClass);
        if (!eventMethod) {
            if (eventSinkRef) env->DeleteGlobalRef(eventSinkRef);
            throwJavaError(env, "Native player event sink is missing onPlayerEvent(String, Double).");
            return 0;
        }
    }

    auto player = std::make_shared<WindowsMpvWebPlayer>();
    try {
        player->initialize(
            hostHwnd,
            sourceUrlText,
            headerLineValues,
            playWhenReady == JNI_TRUE,
            initialPositionMs,
            controlsPageUrlText,
            javaVm,
            decoderPriority,
            nvidiaRtxSuperResolutionEnabled == JNI_TRUE,
            eventSinkRef,
            eventMethod
        );
    } catch (const std::exception &error) {
        player->shutdown();
        throwJavaError(env, error.what());
        return 0;
    }

    return registerPlayerHandle(player);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_warmupWebView2(JNIEnv *env, jobject, jstring controlsPageUrl) {
    std::string controlsPageUrlText = jstringToUtf8(env, controlsPageUrl);
    return startWebView2Warmup(controlsPageUrlText) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_shutdownWebView2Warmup(JNIEnv *, jobject) {
    stopWebView2Warmup();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setWindowsDisplaySleepInhibited(JNIEnv *, jobject, jboolean inhibited) {
    return setDisplaySleepInhibited(inhibited == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_dispose(JNIEnv *, jobject, jlong handle) {
    if (handle <= 0) return;
    std::shared_ptr<WindowsMpvWebPlayer> player;
    {
        std::lock_guard<std::mutex> lock(gPlayersMutex);
        auto it = gPlayers.find(handle);
        if (it != gPlayers.end()) {
            player = std::move(it->second);
            gPlayers.erase(it);
        }
    }
    if (player) player->shutdown();
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_playbackSnapshotJson(JNIEnv *env, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    return newJavaStringUtf8(env, player ? player->playbackSnapshotJson() : "");
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_updateControls(JNIEnv *env, jobject, jlong handle, jstring controlsJson) {
    auto player = playerFromHandle(handle);
    std::string controlsJsonText = jstringToUtf8(env, controlsJson);
    if (player) player->updateControlsJson(controlsJsonText);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_requestFocus(JNIEnv *, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    if (player) player->requestFocus();
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_beginWindowDrag(JNIEnv *, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    if (player) player->beginWindowDrag();
}

static LRESULT CALLBACK pipWindowSubclassProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    WNDPROC oldProc = reinterpret_cast<WNDPROC>(GetPropW(hwnd, L"NuvioPipOldProc"));

    if (message == WM_NCCALCSIZE) {
        return 0;
    }

    if (message == WM_NCHITTEST) {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        RECT rc = {};
        GetWindowRect(hwnd, &rc);
        const int border = 8;
        bool left = (pt.x >= rc.left && pt.x < rc.left + border);
        bool right = (pt.x < rc.right && pt.x >= rc.right - border);
        bool top = (pt.y >= rc.top && pt.y < rc.top + border);
        bool bottom = (pt.y < rc.bottom && pt.y >= rc.bottom - border);

        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
        return HTCLIENT;
    }

    if (message == WM_SIZING) {
        PRECT rc = reinterpret_cast<PRECT>(lParam);
        float ratio = 16.0f / 9.0f;
        HANDLE prop = GetPropW(hwnd, L"NuvioPipRatio");
        if (prop) {
            float r = static_cast<float>(reinterpret_cast<uintptr_t>(prop)) / 10000.0f;
            if (r > 0.05f) ratio = r;
        }

        int minWinW = 320;
        int minWinH = std::max<int>(180, static_cast<int>(std::round(minWinW / ratio)));

        int currentW = std::max<int>(1, rc->right - rc->left);
        int currentH = std::max<int>(1, rc->bottom - rc->top);

        switch (wParam) {
            case WMSZ_LEFT: {
                int winW = std::max<int>(minWinW, currentW);
                int winH = std::max<int>(minWinH, static_cast<int>(std::round(winW / ratio)));
                rc->left = rc->right - winW;
                rc->top = rc->bottom - winH;
                return TRUE;
            }
            case WMSZ_RIGHT: {
                int winW = std::max<int>(minWinW, currentW);
                int winH = std::max<int>(minWinH, static_cast<int>(std::round(winW / ratio)));
                rc->right = rc->left + winW;
                rc->bottom = rc->top + winH;
                return TRUE;
            }
            case WMSZ_TOP: {
                int winH = std::max<int>(minWinH, currentH);
                int winW = std::max<int>(minWinW, static_cast<int>(std::round(winH * ratio)));
                rc->top = rc->bottom - winH;
                rc->right = rc->left + winW;
                return TRUE;
            }
            case WMSZ_BOTTOM: {
                int winH = std::max<int>(minWinH, currentH);
                int winW = std::max<int>(minWinW, static_cast<int>(std::round(winH * ratio)));
                rc->bottom = rc->top + winH;
                rc->right = rc->left + winW;
                return TRUE;
            }
            case WMSZ_BOTTOMRIGHT: {
                int winW, winH;
                if ((float)currentW / (float)currentH > ratio) {
                    winW = std::max<int>(minWinW, currentW);
                    winH = std::max<int>(minWinH, static_cast<int>(std::round(winW / ratio)));
                } else {
                    winH = std::max<int>(minWinH, currentH);
                    winW = std::max<int>(minWinW, static_cast<int>(std::round(winH * ratio)));
                }
                rc->right = rc->left + winW;
                rc->bottom = rc->top + winH;
                return TRUE;
            }
            case WMSZ_BOTTOMLEFT: {
                int winW, winH;
                if ((float)currentW / (float)currentH > ratio) {
                    winW = std::max<int>(minWinW, currentW);
                    winH = std::max<int>(minWinH, static_cast<int>(std::round(winW / ratio)));
                } else {
                    winH = std::max<int>(minWinH, currentH);
                    winW = std::max<int>(minWinW, static_cast<int>(std::round(winH * ratio)));
                }
                rc->left = rc->right - winW;
                rc->bottom = rc->top + winH;
                return TRUE;
            }
            case WMSZ_TOPRIGHT: {
                int winW, winH;
                if ((float)currentW / (float)currentH > ratio) {
                    winW = std::max<int>(minWinW, currentW);
                    winH = std::max<int>(minWinH, static_cast<int>(std::round(winW / ratio)));
                } else {
                    winH = std::max<int>(minWinH, currentH);
                    winW = std::max<int>(minWinW, static_cast<int>(std::round(winH * ratio)));
                }
                rc->right = rc->left + winW;
                rc->top = rc->bottom - winH;
                return TRUE;
            }
            case WMSZ_TOPLEFT: {
                int winW, winH;
                if ((float)currentW / (float)currentH > ratio) {
                    winW = std::max<int>(minWinW, currentW);
                    winH = std::max<int>(minWinH, static_cast<int>(std::round(winW / ratio)));
                } else {
                    winH = std::max<int>(minWinH, currentH);
                    winW = std::max<int>(minWinW, static_cast<int>(std::round(winH * ratio)));
                }
                rc->left = rc->right - winW;
                rc->top = rc->bottom - winH;
                return TRUE;
            }
            default:
                break;
        }
    }

    if (message == WM_GETMINMAXINFO) {
        LPMINMAXINFO mmi = reinterpret_cast<LPMINMAXINFO>(lParam);
        mmi->ptMinTrackSize.x = 320;
        mmi->ptMinTrackSize.y = 180;
        return 0;
    }

    if (message == WM_ERASEBKGND) {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        RECT rc = {};
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return 1;
    }

    if (message == WM_ENTERSIZEMOVE) {
        HANDLE playerProp = GetPropW(hwnd, L"NuvioPipPlayer");
        if (playerProp) {
            jlong playerHandle = static_cast<jlong>(reinterpret_cast<intptr_t>(playerProp));
            auto player = playerFromHandle(playerHandle);
            if (player) {
                player->notifyNativeResizeStarted();
            }
        }
    }

    if (message == WM_WINDOWPOSCHANGED) {
        LRESULT res = oldProc ? CallWindowProcW(oldProc, hwnd, message, wParam, lParam)
                              : DefWindowProcW(hwnd, message, wParam, lParam);
        WINDOWPOS* wp = reinterpret_cast<WINDOWPOS*>(lParam);
        if (!(wp->flags & SWP_NOSIZE) && wp->cx > 0 && wp->cy > 0) {
            RECT clientRect = {};
            GetClientRect(hwnd, &clientRect);
            int w = clientRect.right - clientRect.left;
            int h = clientRect.bottom - clientRect.top;
            if (w > 0 && h > 0) {
                HANDLE playerProp = GetPropW(hwnd, L"NuvioPipPlayer");
                if (playerProp) {
                    jlong playerHandle = static_cast<jlong>(reinterpret_cast<intptr_t>(playerProp));
                    auto player = playerFromHandle(playerHandle);
                    if (player) {
                        player->syncNativeBounds(w, h);
                    }
                }
            }
        }
        return res;
    }

    if (message == WM_EXITSIZEMOVE) {
        LRESULT res = oldProc ? CallWindowProcW(oldProc, hwnd, message, wParam, lParam)
                              : DefWindowProcW(hwnd, message, wParam, lParam);
        HANDLE playerProp = GetPropW(hwnd, L"NuvioPipPlayer");
        if (playerProp) {
            jlong playerHandle = static_cast<jlong>(reinterpret_cast<intptr_t>(playerProp));
            auto player = playerFromHandle(playerHandle);
            if (player) {
                RECT clientRect = {};
                GetClientRect(hwnd, &clientRect);
                int w = clientRect.right - clientRect.left;
                int h = clientRect.bottom - clientRect.top;
                if (w > 0 && h > 0) {
                    player->syncNativeBounds(w, h);
                }
                player->notifyNativeResizeEnded();
                player->requestFocus();
            }
        }
        return res;
    }

    if (message == WM_NCDESTROY) {
        RemovePropW(hwnd, L"NuvioPipRatio");
        RemovePropW(hwnd, L"NuvioPipPlayer");
        RemovePropW(hwnd, L"NuvioPipOldProc");
        if (oldProc) {
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(oldProc));
            return CallWindowProcW(oldProc, hwnd, message, wParam, lParam);
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    if (oldProc) {
        return CallWindowProcW(oldProc, hwnd, message, wParam, lParam);
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setWindowResizable(
    JNIEnv *, jobject, jlong windowHwnd, jboolean enabled
) {
    HWND window = (HWND)(intptr_t)windowHwnd;
    if (!window || !IsWindow(window)) return;
    LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    if (enabled == JNI_TRUE) {
        style |= (WS_THICKFRAME | WS_CLIPCHILDREN);
        style &= ~(WS_CAPTION | WS_SYSMENU | WS_MAXIMIZEBOX | WS_MINIMIZEBOX);
        if (!GetPropW(window, L"NuvioPipOldProc")) {
            WNDPROC oldProc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(pipWindowSubclassProc))
            );
            if (oldProc) {
                SetPropW(window, L"NuvioPipOldProc", reinterpret_cast<HANDLE>(oldProc));
            }
        }
        MARGINS margins = { 1, 1, 1, 1 };
        DwmExtendFrameIntoClientArea(window, &margins);
        DWORD cornerPreference = kDwmwcpRound;
        setDwmWindowAttribute(window, kDwmwaWindowCornerPreference, &cornerPreference, sizeof(cornerPreference));
        COLORREF borderColor = RGB(65, 65, 65);
        setDwmWindowAttribute(window, kDwmwaBorderColor, &borderColor, sizeof(borderColor));
        COLORREF captionColor = RGB(0, 0, 0);
        setDwmWindowAttribute(window, kDwmwaCaptionColor, &captionColor, sizeof(captionColor));
    } else {
        style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX);
        WNDPROC oldProc = reinterpret_cast<WNDPROC>(GetPropW(window, L"NuvioPipOldProc"));
        if (oldProc) {
            SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(oldProc));
            RemovePropW(window, L"NuvioPipOldProc");
        }
        RemovePropW(window, L"NuvioPipPlayer");
        RemovePropW(window, L"NuvioPipRatio");
    }
    SetWindowLongPtrW(window, GWL_STYLE, style);
    SetWindowPos(window, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setWindowAspectRatio(
    JNIEnv *, jobject, jlong windowHwnd, jfloat ratio
) {
    HWND window = (HWND)(intptr_t)windowHwnd;
    if (!window || !IsWindow(window)) return;
    if (ratio <= 0.05f) return;
    uintptr_t ratioInt = static_cast<uintptr_t>(std::round(ratio * 10000.0f));
    SetPropW(window, L"NuvioPipRatio", reinterpret_cast<HANDLE>(ratioInt));
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_layoutNativeSubviews(
    JNIEnv *, jobject, jlong handle
) {
    auto player = playerFromHandle(handle);
    if (player) {
        player->layoutNativeSubviewsAsync();
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_reparentSurfaceNative(JNIEnv *, jobject, jlong handle, jlong hostViewPtr) {
    auto player = playerFromHandle(handle);
    if (player) {
        HWND host = (HWND)(intptr_t)hostViewPtr;
        if (host && IsWindow(host)) {
            HWND rootWindow = GetAncestor(host, GA_ROOT);
            if (rootWindow && IsWindow(rootWindow) && GetPropW(rootWindow, L"NuvioPipOldProc")) {
                SetPropW(rootWindow, L"NuvioPipPlayer", reinterpret_cast<HANDLE>(static_cast<intptr_t>(handle)));
            }
        }
        player->reparentSurface(host);
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setPaused(JNIEnv *, jobject, jlong handle, jboolean paused) {
    auto player = playerFromHandle(handle);
    if (player) player->setPaused(paused == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_seekTo(JNIEnv *, jobject, jlong handle, jlong positionMs) {
    auto player = playerFromHandle(handle);
    if (player) player->seekToMilliseconds(positionMs);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_seekBy(JNIEnv *, jobject, jlong handle, jlong offsetMs) {
    auto player = playerFromHandle(handle);
    if (player) player->seekByMilliseconds(offsetMs);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setSpeed(JNIEnv *, jobject, jlong handle, jfloat speed) {
    auto player = playerFromHandle(handle);
    if (player) player->setSpeed(speed);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_adjustVolume(JNIEnv *, jobject, jlong handle, jfloat delta) {
    auto player = playerFromHandle(handle);
    if (player) player->adjustVolume(delta);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setVolume(JNIEnv *, jobject, jlong handle, jfloat level) {
    auto player = playerFromHandle(handle);
    if (player) player->setVolume(level);
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_durationMs(JNIEnv *, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    return player ? player->durationMs() : 0;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_positionMs(JNIEnv *, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    return player ? player->positionMs() : 0;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_bufferedPositionMs(JNIEnv *, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    return player ? player->bufferedPositionMs() : 0;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_isLoading(JNIEnv *, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    return player && player->isLoading() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_isEnded(JNIEnv *, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    return player && player->isEnded() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_isPaused(JNIEnv *, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    return !player || player->isPaused() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_speed(JNIEnv *, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    return player ? (jfloat)player->speed() : 1.0f;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_volume(JNIEnv *, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    return player ? (jfloat)player->volume() : 1.0f;
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setResizeMode(JNIEnv *, jobject, jlong handle, jint mode) {
    auto player = playerFromHandle(handle);
    if (player) player->setResizeMode(mode);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_audioTracksJson(JNIEnv *env, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    return newJavaStringUtf8(env, player ? player->audioTracksJson() : "[]");
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_stringProperty(JNIEnv *env, jobject, jlong handle, jstring name) {
    auto player = playerFromHandle(handle);
    return newJavaStringUtf8(env, player ? player->mpvStringProperty(jstringToUtf8(env, name).c_str()) : "");
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_subtitleTracksJson(JNIEnv *env, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    return newJavaStringUtf8(env, player ? player->subtitleTracksJson() : "[]");
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_selectAudioTrack(JNIEnv *, jobject, jlong handle, jint trackId) {
    auto player = playerFromHandle(handle);
    if (player) player->selectAudioTrackId(trackId);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setAudioLanguages(JNIEnv *env, jobject, jlong handle, jstring languages) {
    auto player = playerFromHandle(handle);
    if (player) player->setAudioLanguages(jstringToUtf8(env, languages));
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_selectSubtitleTrack(JNIEnv *, jobject, jlong handle, jint trackId) {
    auto player = playerFromHandle(handle);
    if (player) player->selectSubtitleTrackId(trackId);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_loadSecondarySubtitle(JNIEnv *env, jobject, jlong handle, jstring url) {
    auto player = playerFromHandle(handle);
    if (player) player->enqueueSecondary("load", jstringToUtf8(env, url), 0);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_addSubtitleUrl(JNIEnv *env, jobject, jlong handle, jstring url) {
    auto player = playerFromHandle(handle);
    if (player) player->addSubtitleUrl(jstringToUtf8(env, url));
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_clearExternalSubtitles(JNIEnv *, jobject, jlong handle) {
    auto player = playerFromHandle(handle);
    if (player) player->removeExternalSubtitles();
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_clearExternalSubtitlesAndSelect(JNIEnv *, jobject, jlong handle, jint trackId) {
    auto player = playerFromHandle(handle);
    if (player) player->removeExternalSubtitlesAndSelect(trackId);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_applyWindowChrome(
    JNIEnv *,
    jobject,
    jlong windowHwnd,
    jboolean darkMode,
    jint captionColorRgb,
    jint borderColorRgb,
    jint textColorRgb
) {
    HWND hwnd = (HWND)(intptr_t)windowHwnd;
    applyDwmWindowChrome(
        hwnd,
        darkMode == JNI_TRUE,
        rgbIntToColorRef(captionColorRgb),
        rgbIntToColorRef(borderColorRgb),
        rgbIntToColorRef(textColorRgb)
    );

    // The window's default class brush is white, so any region Windows erases before Skia
    // repaints it flashes white. Erase to black instead; against the near-black UI it is
    // invisible even if a repaint lags.
    if (hwnd && IsWindow(hwnd)) {
        SetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND, (LONG_PTR)GetStockObject(BLACK_BRUSH));
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setWindowBorderlessFullscreen(
    JNIEnv *,
    jobject,
    jlong windowHwnd,
    jboolean fullscreen,
    jint x,
    jint y,
    jint width,
    jint height
) {
    setBorderlessFullscreen(
        (HWND)(intptr_t)windowHwnd,
        fullscreen == JNI_TRUE,
        x,
        y,
        width,
        height
    );
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setSubtitleVisible(JNIEnv *, jobject, jlong handle, jboolean visible) {
    auto player = playerFromHandle(handle);
    if (player) player->setSubtitleVisible(visible == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setSubtitleDelayMs(JNIEnv *, jobject, jlong handle, jint delayMs) {
    auto player = playerFromHandle(handle);
    if (player) player->setSubtitleDelayMs(delayMs);
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_applySubtitleStyle(
    JNIEnv *env,
    jobject,
    jlong handle,
    jstring textColor,
    jstring backgroundColor,
    jstring outlineColor,
    jfloat outlineSize,
    jboolean bold,
    jfloat fontSize,
    jint subPos,
    jboolean useLibass,
    jboolean stripSdh
) {
    auto player = playerFromHandle(handle);
    if (!player) return;
    player->applySubtitleStyle(
        jstringToUtf8(env, textColor),
        jstringToUtf8(env, backgroundColor),
        jstringToUtf8(env, outlineColor),
        outlineSize,
        bold == JNI_TRUE,
        fontSize,
        subPos,
        useLibass == JNI_TRUE,
        stripSdh == JNI_TRUE
    );
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setSubtitleAppearance(
    JNIEnv *env,
    jobject,
    jlong handle,
    jstring font,
    jstring fontsDir,
    jstring shadowColor,
    jfloat shadowOffset
) {
    auto player = playerFromHandle(handle);
    if (!player) return;
    player->applySubtitleAppearance(
        jstringToUtf8(env, font),
        jstringToUtf8(env, fontsDir),
        jstringToUtf8(env, shadowColor),
        shadowOffset
    );
}

extern "C" JNIEXPORT void JNICALL
Java_com_nuvio_app_features_player_desktop_NativePlayerBridge_setNowPlayingMetadata(
    JNIEnv *env,
    jobject,
    jlong handle,
    jstring title,
    jstring subtitle,
    jstring artworkUrl
) {
    auto player = playerFromHandle(handle);
    if (!player) return;
    player->setNowPlayingMetadata(
        jstringToUtf8(env, title),
        jstringToUtf8(env, subtitle),
        jstringToUtf8(env, artworkUrl)
    );
}
