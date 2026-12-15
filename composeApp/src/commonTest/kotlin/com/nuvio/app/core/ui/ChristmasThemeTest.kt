package com.nuvio.app.core.ui

import androidx.compose.ui.graphics.Color
import com.nuvio.app.features.membership.CosmeticEntitlements
import com.nuvio.app.features.membership.availableAppThemes
import com.nuvio.app.features.membership.resolveAppTheme
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertTrue

class ChristmasThemeTest {
    @Test
    fun christmasThemeIsAvailableWithoutMembershipAndResolvesDirectly() {
        val available = availableAppThemes(CosmeticEntitlements.None)

        assertTrue(AppTheme.CHRISTMAS in available)
        assertEquals(AppTheme.WHITE, available.first { it != AppTheme.CUSTOM })
        assertEquals(AppTheme.CHRISTMAS, resolveAppTheme(AppTheme.CHRISTMAS, CosmeticEntitlements.None))
    }

    @Test
    fun christmasPaletteProvidesFestiveColorsAndThreeStopAccentGradient() {
        val palette = ThemeColors.getColorPalette(AppTheme.CHRISTMAS)

        assertEquals(ThemeColors.Christmas, palette)
        assertEquals(3, palette.accentGradient.size)
        assertEquals(Color(0xFF0B1310), palette.background)
        assertEquals(Color(0xFFFFD272), palette.focusRing)
    }

    @Test
    fun christmasTokensUsePineAndGoldBordersWithoutChangingDefaultThemes() {
        val christmasTokens = defaultNuvioThemeTokens(ThemeColors.Christmas, amoled = false, colorScheme = null)
        val cinemaTokens = defaultNuvioThemeTokens(ThemeColors.Cinema, amoled = false, colorScheme = null)

        assertEquals(Color(0xFF335044), christmasTokens.colors.borderDefault)
        assertEquals(Color(0xFFC99642).copy(alpha = 0.55f), christmasTokens.colors.borderStrong)
        assertEquals(Color(0xFF252A2A), cinemaTokens.colors.borderDefault)
        assertEquals(Color(0xFF3A4040), cinemaTokens.colors.borderStrong)
    }
}
