package com.nuvio.app.features.player.desktop

import androidx.compose.ui.awt.ComposeWindow
import androidx.compose.ui.graphics.toArgb
import com.nuvio.app.core.ui.AppTheme
import com.nuvio.app.core.ui.CustomThemeColors
import com.nuvio.app.core.ui.ThemeColors
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.awt.Window

private const val NuvioWindowBackgroundRgb = 0x0B0D12
private const val NuvioWindowBorderRgb = 0x1E232E
private const val NuvioWindowTextRgb = 0xF5F7F8
private const val ChristmasWindowBackgroundRgb = 0x0B1310
private const val ChristmasWindowCaptionRgb = 0x121D18
private const val ChristmasWindowBorderRgb = 0xC99642

internal data class DesktopWindowChromeColors(
    val captionColorRgb: Int,
    val borderColorRgb: Int,
    val textColorRgb: Int,
    val awtBackgroundRgb: Int,
)

internal fun resolveDesktopWindowChromeColors(
    appTheme: AppTheme,
    amoled: Boolean,
    customThemeColors: CustomThemeColors = CustomThemeColors.Default,
): DesktopWindowChromeColors {
    if (amoled) {
        return DesktopWindowChromeColors(
            captionColorRgb = 0x000000,
            borderColorRgb = if (appTheme == AppTheme.CHRISTMAS) 0x8F6A2E else 0x000000,
            textColorRgb = NuvioWindowTextRgb,
            awtBackgroundRgb = 0x000000,
        )
    }
    return when (appTheme) {
        AppTheme.CHRISTMAS -> DesktopWindowChromeColors(
            captionColorRgb = ChristmasWindowCaptionRgb,
            borderColorRgb = ChristmasWindowBorderRgb,
            textColorRgb = NuvioWindowTextRgb,
            awtBackgroundRgb = ChristmasWindowBackgroundRgb,
        )
        AppTheme.WHITE -> DesktopWindowChromeColors(
            captionColorRgb = NuvioWindowBackgroundRgb,
            borderColorRgb = NuvioWindowBorderRgb,
            textColorRgb = NuvioWindowTextRgb,
            awtBackgroundRgb = NuvioWindowBackgroundRgb,
        )
        else -> {
            val palette = ThemeColors.getColorPalette(appTheme, customThemeColors)
            val backgroundRgb = palette.background.toArgb() and 0x00FFFFFF
            val borderRgb = palette.backgroundCard.toArgb() and 0x00FFFFFF
            DesktopWindowChromeColors(
                captionColorRgb = backgroundRgb,
                borderColorRgb = borderRgb,
                textColorRgb = NuvioWindowTextRgb,
                awtBackgroundRgb = backgroundRgb,
            )
        }
    }
}

/**
 * Configures Apple's native full-window-content title bar before AWT creates the
 * NSWindow peer. The native traffic-light controls and standard window behavior
 * stay owned by macOS, while the Compose content can render under the title bar.
 */
internal fun configureMacosWindowBeforePeer(window: ComposeWindow) {
    if (DesktopHostOs.current != DesktopHostOs.MACOS) return

    check(!window.isDisplayable) {
        "macOS window chrome must be configured before the native peer is created"
    }
    window.rootPane.apply {
        putClientProperty("apple.awt.fullWindowContent", true)
        putClientProperty("apple.awt.transparentTitleBar", true)
        putClientProperty("apple.awt.windowTitleVisible", false)
    }
}

internal fun applyNativeDesktopWindowChrome(
    window: Window,
    chromeColors: DesktopWindowChromeColors = resolveDesktopWindowChromeColors(AppTheme.WHITE, amoled = false),
) {
    if (DesktopHostOs.current != DesktopHostOs.WINDOWS || !window.isDisplayable) return
    applyWindowsWindowChrome(window, chromeColors)
}

internal suspend fun applyNativeDesktopWindowChromeAsync(
    window: Window,
    chromeColors: DesktopWindowChromeColors = resolveDesktopWindowChromeColors(AppTheme.WHITE, amoled = false),
) {
    if (DesktopHostOs.current != DesktopHostOs.WINDOWS || !window.isDisplayable) return
    val hwnd = runCatching { AwtNativeViewResolver.resolveNativeViewPointer(window) }.getOrNull() ?: return
    withContext(Dispatchers.IO) {
        runCatching {
            NativePlayerBridge.applyWindowChrome(
                windowHwnd = hwnd,
                darkMode = true,
                captionColorRgb = chromeColors.captionColorRgb,
                borderColorRgb = chromeColors.borderColorRgb,
                textColorRgb = chromeColors.textColorRgb,
            )
        }
    }
}

private fun applyWindowsWindowChrome(window: Window, chromeColors: DesktopWindowChromeColors) {
    runCatching {
        NativePlayerBridge.applyWindowChrome(
            windowHwnd = AwtNativeViewResolver.resolveNativeViewPointer(window),
            darkMode = true,
            captionColorRgb = chromeColors.captionColorRgb,
            borderColorRgb = chromeColors.borderColorRgb,
            textColorRgb = chromeColors.textColorRgb,
        )
    }
}
