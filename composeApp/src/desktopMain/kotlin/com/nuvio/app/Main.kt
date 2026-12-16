package com.nuvio.app

import com.nuvio.app.features.autosync.AutoSyncPreferencesDesktop
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.awt.SwingWindow
import androidx.compose.ui.configureSwingGlobalsForCompose
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Modifier
import org.jetbrains.compose.resources.painterResource
import androidx.compose.ui.window.WindowPlacement
import androidx.compose.ui.window.WindowPosition
import androidx.compose.ui.window.application
import androidx.compose.ui.window.rememberWindowState
import androidx.compose.ui.unit.dp
import com.nuvio.app.core.deeplink.handleAppUrl
import com.nuvio.app.core.diagnostics.SentryInitializer
import com.nuvio.app.core.ui.NuvioTheme
import com.nuvio.app.core.ui.ProvideDesktopWindowInsets
import com.nuvio.app.features.discordrpc.DiscordPresenceManager
import com.nuvio.app.features.p2p.P2pStreamingEngine
import com.nuvio.app.features.plugins.configureDesktopQuickJsLibrary
import com.nuvio.app.features.player.PlatformPlayerSurface
import com.nuvio.app.features.player.desktop.DesktopAppFullscreenController
import com.nuvio.app.features.player.desktop.DesktopHostOs
import com.nuvio.app.features.player.desktop.DesktopWindowGeometry
import com.nuvio.app.features.player.desktop.DesktopWindowModeStorage
import com.nuvio.app.features.player.desktop.NativePlayerBridge
import com.nuvio.app.features.player.desktop.validateDesktopWindowGeometry
import com.nuvio.app.features.player.desktop.applyNativeDesktopWindowChromeAsync
import com.nuvio.app.features.player.desktop.configureMacosWindowBeforePeer
import com.nuvio.app.features.player.desktop.installDesktopAppFullscreenShortcuts
import com.nuvio.app.features.player.desktop.preloadNativePlayerBridgeAsync
import com.nuvio.app.features.player.desktop.registerDesktopAppFullscreenToggle
import com.nuvio.app.features.player.desktop.resolveDesktopWindowChromeColors
import com.nuvio.app.features.player.desktop.trackMaximizedBoundsForCurrentScreen
import com.nuvio.app.features.profiles.ProfileRepository
import com.nuvio.app.features.settings.AppIconRepository
import com.nuvio.app.features.settings.ThemeSettingsRepository
import com.nuvio.app.features.settings.applyDesktopRendererPreference
import com.nuvio.app.features.settings.transparentPreviewResource
import java.awt.Desktop
import javax.imageio.ImageIO
import java.awt.Color as AwtColor
import javax.swing.JComponent
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.withContext

private const val MacosDarkAquaAppearance = "NSAppearanceNameDarkAqua"

@OptIn(ExperimentalComposeUiApi::class)
fun main(args: Array<String>) {
    configureWindowsJavaIpc()
    // On Linux, initialize GTK BEFORE AWT/Compose/Skia to prevent GdkDisplayManager
    // type registration conflict (Skiko partially loads GDK without full GTK init).
    if (System.getProperty("os.name", "").lowercase().contains("linux")) {
        runCatching { NativePlayerBridge.initGtkEarly() }
    }
    applyDesktopRendererPreference()
    configureDesktopChrome()
    configureLinuxSwingGlobalsBeforeAwt()
    installDesktopOpenUriHandler()
    handleDesktopLaunchArgs(args)
    // Load cached profile & theme data synchronously so colors and window chrome
    // are available on the very first Compose frame.
    ProfileRepository.loadCachedProfiles()
    ThemeSettingsRepository.ensureLoaded()
    AppIconRepository.ensureLoaded()
    launchDesktopBackgroundStartup()

    application {
        val appIconState by AppIconRepository.state.collectAsState()
        val selectedTheme by ThemeSettingsRepository.selectedTheme.collectAsState()
        val amoledEnabled by ThemeSettingsRepository.amoledEnabled.collectAsState()
        val customThemeColors by ThemeSettingsRepository.customThemeColors.collectAsState()
        val chromeColors = remember(selectedTheme, amoledEnabled, customThemeColors) {
            resolveDesktopWindowChromeColors(selectedTheme, amoledEnabled, customThemeColors)
        }
        val awtBackground = remember(chromeColors.awtBackgroundRgb) {
            AwtColor(chromeColors.awtBackgroundRgb)
        }
        val smokePlayerUrl = (
            System.getProperty("nuvio.desktop.smokePlayerUrl")
                ?: System.getenv("NUVIO_DESKTOP_SMOKE_PLAYER_URL")
            )
            ?.takeIf { it.isNotBlank() }
        LaunchedEffect(Unit) { com.nuvio.app.features.tracking.startPlaybackSyncRetries() }
        val wasFullscreenOnLastExit = remember { DesktopWindowModeStorage.loadWasFullscreen() }
        val wasMaximizedOnLastExit = remember { DesktopWindowModeStorage.loadWasMaximized() }
        val savedGeometry = remember {
            val raw = DesktopWindowModeStorage.loadWindowedGeometry()
            val screenBounds = runCatching {
                java.awt.GraphicsEnvironment.getLocalGraphicsEnvironment().screenDevices
                    .map { it.defaultConfiguration.bounds }
            }.getOrDefault(emptyList())
            validateDesktopWindowGeometry(raw, screenBounds)
        }
        val testMonitorBounds = remember {
            System.getenv("NUVIO_DESKTOP_TEST_MONITOR")?.toInt()?.let { number ->
                val devices = java.awt.GraphicsEnvironment.getLocalGraphicsEnvironment().screenDevices
                require(number in 1..devices.size) { "Requested test monitor is unavailable" }
                devices[number - 1].defaultConfiguration.bounds
            }
        }
        val restoresMaximizedWindowPlacement = DesktopHostOs.current != DesktopHostOs.MACOS
        val initialPlacement = when {
            testMonitorBounds != null -> WindowPlacement.Floating
            wasFullscreenOnLastExit && DesktopHostOs.current != DesktopHostOs.WINDOWS -> {
                WindowPlacement.Fullscreen
            }
            wasMaximizedOnLastExit == false && savedGeometry != null -> {
                WindowPlacement.Floating
            }
            restoresMaximizedWindowPlacement -> {
                WindowPlacement.Maximized
            }
            else -> WindowPlacement.Floating
        }
        val isStartingMaximizedOrFullscreen =
            initialPlacement == WindowPlacement.Maximized || initialPlacement == WindowPlacement.Fullscreen
        val maxScreenBounds = remember {
            runCatching {
                java.awt.GraphicsEnvironment.getLocalGraphicsEnvironment().maximumWindowBounds
            }.getOrNull()
        }
        val initialWidth = when {
            testMonitorBounds != null -> minOf(1280, testMonitorBounds.width - 64).dp
            isStartingMaximizedOrFullscreen && maxScreenBounds != null -> maxScreenBounds.width.dp
            savedGeometry != null -> savedGeometry.width.dp
            else -> 1280.dp
        }
        val initialHeight = when {
            testMonitorBounds != null -> minOf(820, testMonitorBounds.height - 96).dp
            isStartingMaximizedOrFullscreen && maxScreenBounds != null -> maxScreenBounds.height.dp
            savedGeometry != null -> savedGeometry.height.dp
            else -> 820.dp
        }
        val windowState = rememberWindowState(
            width = initialWidth,
            height = initialHeight,
            position = testMonitorBounds?.let { WindowPosition.Absolute((it.x + 32).dp, (it.y + 32).dp) }
                ?: if (!isStartingMaximizedOrFullscreen && savedGeometry != null) {
                    WindowPosition.Absolute(x = savedGeometry.x.dp, y = savedGeometry.y.dp)
                } else {
                    WindowPosition.PlatformDefault
                },
            // Windows fullscreen is emulated natively (see DesktopAppFullscreenController)
            // rather than driven by WindowPlacement, so it's restored separately below.
            placement = initialPlacement,
        )
        val fullscreenController = remember { DesktopAppFullscreenController() }
        var activeDesktopWindow: java.awt.Window? = remember { null }
        fun persistWindowState(targetWindow: java.awt.Window?) {
            val resolvedWindow = targetWindow ?: return
            val isFullscreen = fullscreenController.isFullscreen(resolvedWindow, windowState)
            val placement = windowState.placement
            val position = windowState.position
            val size = windowState.size
            val shouldSaveMaximized = !isFullscreen && restoresMaximizedWindowPlacement
            val isWindowed = placement == WindowPlacement.Floating && !isFullscreen
            val geometry = if (isWindowed && position.isSpecified) {
                DesktopWindowGeometry(
                    x = position.x.value,
                    y = position.y.value,
                    width = size.width.value,
                    height = size.height.value,
                )
            } else {
                null
            }
            if (shouldSaveMaximized) {
                DesktopWindowModeStorage.saveWasMaximized(placement == WindowPlacement.Maximized)
            }
            if (geometry != null) {
                DesktopWindowModeStorage.saveWindowedGeometry(geometry)
            }
        }

        SwingWindow(
            onCloseRequest = {
                runCatching { persistWindowState(activeDesktopWindow) }
                P2pStreamingEngine.shutdown()
                DiscordPresenceManager.shutdown()
                SentryInitializer.close()
                exitApplication()
            },
            title = if (smokePlayerUrl == null) "Nuvio Cinema" else "Nuvio Cinema Player Smoke",
            state = windowState,
            icon = painterResource(appIconState.selected.transparentPreviewResource),
            init = ::configureMacosWindowBeforePeer,
        ) {
            SideEffect {
                activeDesktopWindow = window
                window.background = awtBackground
                window.rootPane.background = awtBackground
                window.contentPane.background = awtBackground
                (window.contentPane as? JComponent)?.isOpaque = true
            }
            LaunchedEffect(window, appIconState.selected) {
                val backgroundSuffix = "-transparent"
                val iconPath = "icons/app-icon-${appIconState.selected.key}$backgroundSuffix.png"
                val image = withContext(Dispatchers.IO) {
                    Thread.currentThread().contextClassLoader.getResourceAsStream(iconPath)?.use { stream ->
                        ImageIO.read(stream)
                    }
                }
                if (image != null) {
                    window.iconImages = listOf(image)
                }
            }

            LaunchedEffect(window, chromeColors) {
                applyNativeDesktopWindowChromeAsync(window, chromeColors)
            }
            LaunchedEffect(window) {
                installLinuxExtendedMouseButtons()
                // Windows fullscreen is emulated natively and isn't reflected by
                // WindowPlacement, so it must be re-applied once the window peer exists.
                fullscreenController.applyRestoredFullscreenState(window, windowState, testMonitorBounds == null && wasFullscreenOnLastExit)
            }
            LaunchedEffect(windowState) {
                // Covers OS-driven placement changes too (e.g. the native macOS
                // green-button fullscreen toggle), not just our own shortcuts.
                if (DesktopHostOs.current != DesktopHostOs.WINDOWS) {
                    snapshotFlow { windowState.placement }
                        .collect { placement ->
                            DesktopWindowModeStorage.saveWasFullscreen(placement == WindowPlacement.Fullscreen)
                        }
                }
            }
            LaunchedEffect(windowState) {
                // Only persist geometry while windowed: fullscreen/native-Windows-fullscreen
                // coordinates aren't a meaningful "windowed position" to restore later.
                snapshotFlow { Triple(windowState.placement, windowState.position, windowState.size) }
                    .collectLatest {
                        delay(300L)
                        withContext(Dispatchers.IO) {
                            persistWindowState(window)
                        }
                    }
            }
            DisposableEffect(window, windowState) {
                val unregisterFullscreenToggle = registerDesktopAppFullscreenToggle(
                    handler = { targetWindow ->
                        if (targetWindow == null || targetWindow === window) {
                            fullscreenController.toggle(window, windowState)
                            DesktopWindowModeStorage.saveWasFullscreen(
                                fullscreenController.isFullscreen(window, windowState),
                            )
                        }
                    },
                    isFullscreen = { targetWindow ->
                        (targetWindow == null || targetWindow === window) &&
                            fullscreenController.isFullscreen(window, windowState)
                    },
                )
                val uninstallFullscreenShortcuts = installDesktopAppFullscreenShortcuts(window)
                val untrackMaximizedBounds = window.trackMaximizedBoundsForCurrentScreen()
                onDispose {
                    fullscreenController.dispose(window)
                    uninstallFullscreenShortcuts()
                    untrackMaximizedBounds()
                    unregisterFullscreenToggle()
                }
            }

            if (smokePlayerUrl == null) {
                ProvideDesktopWindowInsets(isFullscreen = windowState.placement == WindowPlacement.Fullscreen) {
                    MiddleClickAutoscroll { App() }
                }
            } else {
                // The player surface reads LocalNuvioPlatformDensity, which only
                // NuvioTheme provides — the bare smoke harness must supply it too.
                val playbackProbe = remember { com.nuvio.app.features.player.desktop.PlaybackPerformanceProbe() }
                NuvioTheme {
                    PlatformPlayerSurface(
                        sourceUrl = smokePlayerUrl,
                        modifier = Modifier.fillMaxSize(),
                        onControllerReady = {},
                        onSnapshot = playbackProbe::record,
                        onError = {},
                    )
                }
            }
        }
    }
}

private fun launchDesktopBackgroundStartup() {
    Thread {
        runCatching { SentryInitializer.start() }
        runCatching { configureDesktopQuickJsLibrary() }
        runCatching { AutoSyncPreferencesDesktop.initialize() }
        runCatching { DiscordPresenceManager.start() }
        preloadNativePlayerBridgeAsync()
    }.apply {
        name = "nuvio-desktop-startup"
        isDaemon = true
        start()
    }
}

private fun configureDesktopChrome() {
    if (System.getProperty("os.name").contains("mac", ignoreCase = true)) {
        System.setProperty("apple.awt.application.appearance", MacosDarkAquaAppearance)
    }
}

// application {} applies Compose's Swing globals, which on Linux include Skiko's
// display-scale detection (it sets sun.java2d.uiScale). AWT reads that property
// once, when its graphics environment starts, and installDesktopOpenUriHandler()
// starts it before application {} runs, which left the UI at 1x on HiDPI Linux
// desktops (#514). Apply the globals before anything touches AWT.
@OptIn(ExperimentalComposeUiApi::class)
private fun configureLinuxSwingGlobalsBeforeAwt() {
    if (DesktopHostOs.current != DesktopHostOs.LINUX) return
    if (System.getProperty("compose.application.configure.swing.globals") != "true") return
    // Skiko's detection overwrites sun.java2d.uiScale, so keep an explicitly
    // set scale (the documented #514 workaround) working by skipping it.
    configureSwingGlobalsForCompose(
        useAutoDpiOnLinux = System.getProperty("sun.java2d.uiScale") == null &&
            System.getProperty("skiko.linux.autodpi", "true") == "true",
    )
}

private fun installDesktopOpenUriHandler() {
    if (!Desktop.isDesktopSupported()) return
    val desktop = runCatching { Desktop.getDesktop() }.getOrNull() ?: return
    if (!desktop.isSupported(Desktop.Action.APP_OPEN_URI)) return

    runCatching {
        desktop.setOpenURIHandler { event ->
            event.uri
                ?.toString()
                ?.trim()
                ?.takeIf(::isDesktopAppUrl)
                ?.let(::handleAppUrl)
        }
    }
}

private fun handleDesktopLaunchArgs(args: Array<String>) {
    args.asSequence()
        .map(String::trim)
        .filter(::isDesktopAppUrl)
        .forEach(::handleAppUrl)
}

private fun isDesktopAppUrl(value: String): Boolean =
    value.startsWith("nuvio://", ignoreCase = true) ||
        value.startsWith("stremio://", ignoreCase = true)

/** Use Java's TCP pipe fallback: AF_UNIX connect fails on some Windows hosts. */
private fun configureWindowsJavaIpc() {
    if (!System.getProperty("os.name", "").startsWith("Windows", ignoreCase = true)) return
    if (System.getProperty("jdk.net.unixdomain.tmpdir") != null) return
    val directory = com.nuvio.app.core.storage.DesktopStorage.cacheDir
    val resolved = java.nio.file.Files.createDirectories(directory).toRealPath()
    // Make the AF_UNIX bind fail regardless of the user's profile path length.
    // PipeImpl then selects its built-in loopback TCP implementation. Merely
    // resolving TEMP is insufficient: short resolved paths can still bind but
    // fail to connect, where Java 17 does not retry using TCP.
    val fallback = resolved.resolve("java-ipc-tcp-fallback-" + "x".repeat(120))
    System.setProperty("jdk.net.unixdomain.tmpdir", fallback.toString())
}


