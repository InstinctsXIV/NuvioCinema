# Nuvio Cinema — Longevity & Maintenance Guide

This document records the toolchain pins, vendored binaries, modular boundaries, and pre-release checks used to keep the independent **Nuvio Cinema** Windows fork maintainable over time.

## 1. Pinned Toolchain & Core Dependencies

| Component | Current Version | Source / Location |
|---|---|---|
| Kotlin | `2.4.10` | `gradle/libs.versions.toml` |
| Compose Multiplatform | `1.13.0` | `gradle/libs.versions.toml` |
| Material 3 | `1.13.0` | `gradle/libs.versions.toml` |
| Ktor / Supabase | `3.4.1` / `3.4.1` | `gradle/libs.versions.toml` |
| Coil | `3.6.3` | `gradle/libs.versions.toml` |
| QuickJS | `1.0.15` | `gradle/libs.versions.toml` |
| Gradle | `9.4.1` | `gradle/wrapper/gradle-wrapper.properties` |
| Java (Windows build) | Temurin JDK `17` | `../toolchains/java17` via `../bootstrap-toolchains.ps1` |
| WebView2 SDK (Windows) | `1.0.4078.44` | `../toolchains/webview2` via `../bootstrap-toolchains.ps1` |
| C++ Compiler | Visual Studio 2022 MSVC x64 (`vcvars64.bat`) | Host Visual Studio Build Tools |

> Note: `kmpalette` remains on `4.0.0-beta02` (latest 4.x artifact).

## 2. Vendored Windows Native Binaries

* `composeApp/src/desktopMain/native/windows/runtime/libmpv-2.dll` — Windows `libmpv` playback engine (FFmpeg + TLS + D3D11VA + libass).
* `composeApp/src/desktopMain/native/windows/engine/nuvio_engine.dll` + `composeApp/libs/nuvio-engine-jvm-0.1.6.jar` — P2P torrent streaming engine.

When refreshing either binary:
1. Record the upstream release tag and SHA-256 checksums before replacing files.
2. Verify `player_bridge.cpp` compiles cleanly (`:composeApp:buildWindowsPlayerBridge`) and `NativePlayerBridge.kt` runtime dependency list matches any new DLL dependencies.
3. Run a real playback check covering D3D11VA hardware decode, seeking, Primary + Secondary subtitles, screenshot capture (`Alt+V` -> Save screenshot), and `Alt+V` picture/audio delay adjustments.

## 3. Upstream Sync Workflow (`NuvioMedia/NuvioDesktop`)

* Upstream base commit: `a021aae1241de0f94267b16163fbe7f6e0bd9061` (`Dev`).
* Remote `upstream` points to `https://github.com/NuvioMedia/NuvioDesktop.git`.
* Prefer cherry-picking or selective diffs rather than blind merges, especially around the high-churn files:
  * `composeApp/build.gradle.kts`
  * `composeApp/src/desktopMain/native/windows/player_bridge.cpp`
  * `composeApp/src/desktopMain/kotlin/com/nuvio/app/features/player/desktop/NativePlayerController.kt`
  * `composeApp/src/desktopMain/resources/player-ui/controls.js`
* Keep Cinema-specific UI additions in modular files (`cinema-diagnostics.js`, `dual-subtitles.js`, `dual-subtitles.css`, `cinema-av-panel.js`, `cinema-av-panel.css`, `CinemaStreamFilters.kt`, `CinemaStreamFilterStorage*.kt`, `PlaybackSyncDelivery.desktop.kt`, `TrackingClientSetup.desktop.kt`).

## 4. Sandboxed Testing & Live App Isolation

* `:composeApp:desktopTest` in `composeApp/build.gradle.kts` redirects `APPDATA`, `LOCALAPPDATA`, `XDG_CONFIG_HOME`, `XDG_CACHE_HOME`, and `NUVIO_TRACKING_CONFIG` into `composeApp/build/test-appdata` (cleared on each test run).
* Tests must **never** call `DesktopStorage.wipe()` directly against `DesktopStorage.rootDir` (use `DesktopStorage.wipeDirectory(tempDir, ...)`).
* Never install a development MSI over `C:\Program Files\NuvioCinema` without intentionally incrementing `DesktopVersion.properties` and verifying installer payload SHA-256 sums.

## 5. Pre-Release Verification Checklist

Run from the repository root:

1. `powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\test-windows-native.ps1`
2. `node scripts/test-dual-subtitles.cjs`
3. `node scripts/player-ui-tests/test.cjs`
4. `powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\build-windows-local.ps1` (`:composeApp:createDistributable` + `:composeApp:desktopTest`)
5. For MSI releases: `powershell -NoProfile -ExecutionPolicy Bypass -Command "& '.\scripts\build-windows-local.ps1' -Tasks @(':composeApp:packageMsi')"` and verify administrative extraction SHA-256 against the tested app image.
6. Stage each packaged release (`.msi`, `README.md`, `installer-verification.json`, `SHA256SUMS.txt`) into its own versioned folder under `../Packages/<VERSION_NAME>/` (e.g., `../Packages/0.1.42-cinema.13/`).
