package com.nuvio.app.features.home

import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.gestures.animateScrollBy
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.runtime.withFrameNanos
import java.awt.GraphicsEnvironment
import java.lang.management.ManagementFactory
import java.nio.file.Files
import java.nio.file.Path
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.*

@Composable
internal actual fun HomePerformanceProbe(state: LazyListState, ready: Boolean) {
    val output = remember { System.getenv("NUVIO_HOME_BENCHMARK_OUTPUT")?.takeIf(String::isNotBlank) }
    LaunchedEffect(ready, output) {
        if (!ready || output == null) return@LaunchedEffect
        delay(3000)
        val runs = mutableListOf<JsonElement>()
        repeat(3) { run ->
            state.scrollToItem(0)
            delay(1000)
            val intervals = mutableListOf<Double>()
            var last = 0L
            var distance = 0f
            val cpuStart = ProcessHandle.current().info().totalCpuDuration().orElse(java.time.Duration.ZERO).toNanos()
            val started = System.nanoTime()
            coroutineScope {
                val sampler = launch {
                    while (true) withFrameNanos { now ->
                        if (last != 0L) intervals.add((now - last) / 1_000_000.0)
                        last = now
                    }
                }
                distance += state.animateScrollBy(2400f, tween(12000, easing = LinearEasing))
                distance += -state.animateScrollBy(-2400f, tween(12000, easing = LinearEasing))
                sampler.cancel()
            }
            val elapsedMs = (System.nanoTime() - started) / 1_000_000.0
            val cpuMs = (ProcessHandle.current().info().totalCpuDuration().orElse(java.time.Duration.ZERO).toNanos() - cpuStart) / 1_000_000.0
            val sorted = intervals.sorted()
            fun percentile(p: Double) = sorted.getOrElse(((sorted.size - 1) * p).toInt().coerceAtLeast(0)) { 0.0 }
            runs += buildJsonObject {
                put("run", run + 1); put("elapsed_ms", elapsedMs); put("distance_px", distance)
                put("frame_callbacks", intervals.size); put("frame_interval_p50_ms", percentile(.50))
                put("frame_interval_p95_ms", percentile(.95)); put("frame_interval_p99_ms", percentile(.99))
                put("intervals_over_33_3_ms", intervals.count { it > 33.3 })
                put("process_cpu_ms", cpuMs); put("heap_used_mb", ManagementFactory.getMemoryMXBean().heapMemoryUsage.used / 1048576)
                put("catalog_rows", HomeRepository.uiState.value.sections.size)
                put("catalog_posters", HomeRepository.uiState.value.sections.sumOf { it.items.size })
            }
        }
        val result = buildJsonObject {
            put("metric", "Compose frame callback intervals during actual Home scrolling; not GPU presentation times")
            put("refresh_hz", GraphicsEnvironment.getLocalGraphicsEnvironment().defaultScreenDevice.displayMode.refreshRate)
            put("runs", JsonArray(runs))
        }
        withContext(Dispatchers.IO) {
            val path = Path.of(output); Files.createDirectories(path.parent)
            Files.writeString(path, Json { prettyPrint = true }.encodeToString(JsonObject.serializer(), result))
        }
    }
}
