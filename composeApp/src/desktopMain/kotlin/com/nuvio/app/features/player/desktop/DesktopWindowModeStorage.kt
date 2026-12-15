package com.nuvio.app.features.player.desktop

import com.nuvio.app.core.storage.DesktopStorage
import java.awt.Rectangle

internal const val MIN_DESKTOP_WINDOW_WIDTH = 640f
internal const val MIN_DESKTOP_WINDOW_HEIGHT = 400f

internal fun validateDesktopWindowGeometry(
    saved: DesktopWindowGeometry?,
    screenBounds: List<Rectangle>,
): DesktopWindowGeometry? {
    val geometry = saved ?: return null
    if (!geometry.x.isFinite() || !geometry.y.isFinite() ||
        !geometry.width.isFinite() || !geometry.height.isFinite()
    ) {
        return null
    }
    if (geometry.width < MIN_DESKTOP_WINDOW_WIDTH || geometry.height < MIN_DESKTOP_WINDOW_HEIGHT) {
        return null
    }
    if (screenBounds.isEmpty()) return geometry
    val windowRect = Rectangle(
        geometry.x.toInt(),
        geometry.y.toInt(),
        geometry.width.toInt(),
        geometry.height.toInt(),
    )
    return geometry.takeIf { screenBounds.any { screen -> screen.intersects(windowRect) } }
}

/**
 * Persists desktop window mode/geometry across launches:
 * - whether the app was last closed in fullscreen mode
 * - the last windowed (non-fullscreen) position and size
 *
 * This is intentionally a global (non profile-scoped) preference: it reflects
 * the state of the OS window itself rather than per-user app data.
 */
internal data class DesktopWindowGeometry(
    val x: Float,
    val y: Float,
    val width: Float,
    val height: Float,
)

internal object DesktopWindowModeStorage {
    private const val WasFullscreenKey = "was_fullscreen"
    private const val WasMaximizedKey = "was_maximized"
    private const val WindowXKey = "window_x"
    private const val WindowYKey = "window_y"
    private const val WindowWidthKey = "window_width"
    private const val WindowHeightKey = "window_height"
    private val store = DesktopStorage.store("nuvio_window_state")

    fun loadWasFullscreen(): Boolean =
        store.getBoolean(WasFullscreenKey) ?: false

    fun saveWasFullscreen(fullscreen: Boolean) {
        store.putBoolean(WasFullscreenKey, fullscreen)
    }

    fun loadWasMaximized(): Boolean? =
        store.getBoolean(WasMaximizedKey)

    fun saveWasMaximized(maximized: Boolean) {
        store.putBoolean(WasMaximizedKey, maximized)
    }

    fun loadWindowedGeometry(): DesktopWindowGeometry? {
        val x = store.getFloat(WindowXKey) ?: return null
        val y = store.getFloat(WindowYKey) ?: return null
        val width = store.getFloat(WindowWidthKey) ?: return null
        val height = store.getFloat(WindowHeightKey) ?: return null
        return DesktopWindowGeometry(x = x, y = y, width = width, height = height)
    }

    fun saveWindowedGeometry(geometry: DesktopWindowGeometry) {
        store.putAll(
            mapOf(
                WindowXKey to geometry.x.toString(),
                WindowYKey to geometry.y.toString(),
                WindowWidthKey to geometry.width.toString(),
                WindowHeightKey to geometry.height.toString(),
            ),
        )
    }
}
