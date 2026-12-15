package com.nuvio.app.features.player.desktop

import java.awt.Rectangle
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNull

class DesktopWindowGeometryTest {

    @Test
    fun `rejects minimized off-screen tiny and non-finite bounds while keeping visible windows`() {
        val monitors = listOf(Rectangle(0, 0, 1920, 1080))

        val valid = DesktopWindowGeometry(x = 120f, y = 80f, width = 1280f, height = 720f)
        assertEquals(valid, validateDesktopWindowGeometry(valid, monitors))

        val minimized = DesktopWindowGeometry(x = -32000f, y = -32000f, width = 1280f, height = 720f)
        assertNull(validateDesktopWindowGeometry(minimized, monitors))

        val disconnectedSecondMonitor = DesktopWindowGeometry(x = 2200f, y = 100f, width = 1280f, height = 720f)
        assertNull(validateDesktopWindowGeometry(disconnectedSecondMonitor, monitors))

        val tiny = DesktopWindowGeometry(x = 50f, y = 50f, width = 200f, height = 150f)
        assertNull(validateDesktopWindowGeometry(tiny, monitors))

        val nonFinite = DesktopWindowGeometry(x = Float.NaN, y = 50f, width = 1280f, height = 720f)
        assertNull(validateDesktopWindowGeometry(nonFinite, monitors))
    }
}
