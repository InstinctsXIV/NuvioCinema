package com.nuvio.app.core.ui

import androidx.compose.foundation.Canvas
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp
import kotlin.math.PI
import kotlin.math.sin

private data class FestiveFlake(
    val baseX: Float,
    val baseY: Float,
    val radiusDp: Float,
    val speedY: Float,
    val driftX: Float,
    val swayFreq: Float,
    val phase: Float,
    val alpha: Float,
    val isWarmBokeh: Boolean,
)

private val festiveFlakes: List<FestiveFlake> = List(38) { index ->
    val seed1 = ((index * 73 + 19) % 100) / 100f
    val seed2 = ((index * 41 + 57) % 100) / 100f
    val seed3 = ((index * 29 + 11) % 100) / 100f
    val isWarm = index % 5 == 0
    FestiveFlake(
        baseX = seed1,
        baseY = seed2,
        radiusDp = if (isWarm) 2.0f + seed3 * 1.6f else 1.0f + seed3 * 1.5f,
        speedY = if (isWarm) 0.015f + seed1 * 0.018f else 0.020f + seed3 * 0.028f,
        driftX = (seed2 - 0.5f) * 0.012f,
        swayFreq = 0.75f + seed1 * 0.9f,
        phase = seed3 * (2f * PI.toFloat()),
        alpha = if (isWarm) 0.22f + seed1 * 0.18f else 0.18f + seed2 * 0.26f,
        isWarmBokeh = isWarm,
    )
}

private val fairyBulbColors = listOf(
    Color(0xFFFFD57E),
    Color(0xFFFF5C77),
    Color(0xFF7CE8A6),
    Color(0xFFFFD57E),
    Color(0xFFFF5C77),
    Color(0xFFFFF3D6),
    Color(0xFFFFD57E),
)

/**
 * Non-interactive snowfall and top holiday glow rendered behind floating chrome.
 * Automatically stops advancing frames when inactive or while playback is visible.
 */
@Composable
internal fun FestiveAtmosphereOverlay(
    active: Boolean,
    showAmbientGlow: Boolean,
    modifier: Modifier = Modifier,
) {
    val isScreenActive = LocalScreenActive.current
    val shouldAnimate = active && isScreenActive
    var elapsedSeconds by remember { mutableFloatStateOf(0f) }

    LaunchedEffect(shouldAnimate) {
        if (!shouldAnimate) return@LaunchedEffect
        var lastFrameNanos = withFrameNanos { it }
        while (true) {
            val now = withFrameNanos { it }
            val dt = ((now - lastFrameNanos) / 1_000_000_000f).coerceIn(0f, 0.05f)
            lastFrameNanos = now
            elapsedSeconds += dt
        }
    }

    Canvas(modifier = modifier) {
        if (size.width <= 0f || size.height <= 0f) return@Canvas

        if (showAmbientGlow) {
            val glowHeight = minOf(size.height * 0.36f, 260.dp.toPx())
            drawRect(
                brush = Brush.verticalGradient(
                    0f to Color(0xFFFFCC66).copy(alpha = 0.14f),
                    0.42f to Color(0xFFD9233B).copy(alpha = 0.07f),
                    1f to Color.Transparent,
                    startY = 0f,
                    endY = glowHeight,
                ),
            )
        }

        val time = elapsedSeconds
        for (flake in festiveFlakes) {
            val yNorm = ((flake.baseY + time * flake.speedY) % 1.06f) - 0.03f
            val sway = sin(time * flake.swayFreq + flake.phase) * 0.014f
            val xNorm = ((flake.baseX + time * flake.driftX + sway) % 1f + 1f) % 1f
            val center = Offset(xNorm * size.width, yNorm * size.height)
            val radiusPx = flake.radiusDp.dp.toPx()

            val baseColor = if (flake.isWarmBokeh) Color(0xFFFFE096) else Color(0xFFF8FCFF)
            if (flake.isWarmBokeh || flake.radiusDp >= 1.8f) {
                drawCircle(
                    color = baseColor.copy(alpha = flake.alpha * 0.28f),
                    radius = radiusPx * 2.2f,
                    center = center,
                )
            }
            drawCircle(
                color = baseColor.copy(alpha = flake.alpha),
                radius = radiusPx,
                center = center,
            )
        }
    }
}

/**
 * Tiny twinkling warm fairy lights docked along the lower edge of the desktop navigation pill.
 */
@Composable
internal fun NavBarFairyLightsOverlay(
    active: Boolean,
    modifier: Modifier = Modifier,
) {
    val isScreenActive = LocalScreenActive.current
    val shouldAnimate = active && isScreenActive
    var elapsedSeconds by remember { mutableFloatStateOf(0f) }

    LaunchedEffect(shouldAnimate) {
        if (!shouldAnimate) return@LaunchedEffect
        var lastFrameNanos = withFrameNanos { it }
        while (true) {
            val now = withFrameNanos { it }
            val dt = ((now - lastFrameNanos) / 1_000_000_000f).coerceIn(0f, 0.05f)
            lastFrameNanos = now
            elapsedSeconds += dt
        }
    }

    Canvas(modifier = modifier) {
        if (size.width <= 0f || size.height <= 0f) return@Canvas
        val count = fairyBulbColors.size
        val y = size.height - 2.5.dp.toPx()
        val haloRadius = 5.dp.toPx()
        val bulbRadius = 1.6.dp.toPx()

        for (i in 0 until count) {
            val xFraction = 0.10f + (0.80f * i / (count - 1).coerceAtLeast(1))
            val phase = i * 1.15f
            val freq = 2.0f + (i % 3) * 0.45f
            val twinkle = 0.48f + 0.52f * ((sin(elapsedSeconds * freq + phase) + 1f) * 0.5f)
            val color = fairyBulbColors[i]
            val center = Offset(size.width * xFraction, y)

            drawCircle(
                color = color.copy(alpha = 0.30f * twinkle),
                radius = haloRadius,
                center = center,
            )
            drawCircle(
                color = color.copy(alpha = 0.92f * twinkle),
                radius = bulbRadius,
                center = center,
            )
        }
    }
}
