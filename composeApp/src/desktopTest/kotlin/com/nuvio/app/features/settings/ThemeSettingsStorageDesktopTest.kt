package com.nuvio.app.features.settings

import com.nuvio.app.core.ui.AppTheme
import com.nuvio.app.features.player.desktop.resolveDesktopWindowChromeColors
import java.util.Locale
import kotlin.test.Test
import kotlin.test.assertEquals

class ThemeSettingsStorageDesktopTest {
    @Test
    fun `device language resolves to captured system locale`() {
        val systemLocale = Locale.forLanguageTag("en-US")

        assertEquals(systemLocale, resolveDesktopAppLocale(AppLanguage.DEVICE.code, systemLocale))
    }

    @Test
    fun `explicit language resolves from its language tag`() {
        val systemLocale = Locale.forLanguageTag("en-US")

        assertEquals(
            Locale.forLanguageTag("pt-BR"),
            resolveDesktopAppLocale("pt-BR", systemLocale),
        )
    }

    @Test
    fun `desktop window chrome uses cozy holiday pine and gold for christmas theme`() {
        val chrome = resolveDesktopWindowChromeColors(AppTheme.CHRISTMAS, amoled = false)

        assertEquals(0x121D18, chrome.captionColorRgb)
        assertEquals(0xC99642, chrome.borderColorRgb)
        assertEquals(0x0B1310, chrome.awtBackgroundRgb)
    }

    @Test
    fun `desktop window chrome preserves default dark charcoal for white theme and black for amoled`() {
        val whiteChrome = resolveDesktopWindowChromeColors(AppTheme.WHITE, amoled = false)
        val amoledChristmasChrome = resolveDesktopWindowChromeColors(AppTheme.CHRISTMAS, amoled = true)

        assertEquals(0x0B0D12, whiteChrome.captionColorRgb)
        assertEquals(0x1E232E, whiteChrome.borderColorRgb)
        assertEquals(0x000000, amoledChristmasChrome.captionColorRgb)
        assertEquals(0x8F6A2E, amoledChristmasChrome.borderColorRgb)
    }
}
