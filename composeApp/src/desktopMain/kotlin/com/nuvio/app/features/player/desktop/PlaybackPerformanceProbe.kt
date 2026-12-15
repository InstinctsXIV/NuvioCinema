package com.nuvio.app.features.player.desktop

import com.nuvio.app.features.player.PlayerPlaybackSnapshot
import java.nio.file.Files
import java.nio.file.Path
import java.util.concurrent.atomic.AtomicBoolean
import kotlinx.serialization.json.*

/** Local, opt-in diagnostics. Never records source URLs, headers or credentials. */
internal class PlaybackPerformanceProbe {
    private val output = System.getenv("NUVIO_PLAYBACK_BENCHMARK_OUTPUT")?.takeIf(String::isNotBlank)
    private val started = System.nanoTime()
    private var firstPlayingMs: Double? = null
    private var loadingSince: Long? = null
    private var rebufferMs = 0.0
    private var rebufferCount = 0
    private var samples = 0
    private val written = AtomicBoolean(false)

    fun record(snapshot: PlayerPlaybackSnapshot) {
        if (output == null || written.get()) return
        samples++
        val now = System.nanoTime()
        if (snapshot.isPlaying && firstPlayingMs == null) firstPlayingMs = (now - started) / 1_000_000.0
        if (firstPlayingMs != null) {
            if (snapshot.isLoading && loadingSince == null) { loadingSince = now; rebufferCount++ }
            if (!snapshot.isLoading) loadingSince?.let { rebufferMs += (now - it) / 1_000_000.0; loadingSince = null }
        }
        if (snapshot.positionMs >= 30_000 || snapshot.isEnded) {
            val result = buildJsonObject {
                put("first_playing_snapshot_ms", firstPlayingMs?.let(::JsonPrimitive) ?: JsonNull)
                put("elapsed_ms", (now - started) / 1_000_000.0); put("position_ms", snapshot.positionMs)
                put("duration_ms", snapshot.durationMs); put("buffer_ahead_ms", snapshot.bufferedPositionMs - snapshot.positionMs)
                put("rebuffer_count", rebufferCount); put("rebuffer_ms", rebufferMs)
                put("video_width", snapshot.videoWidth); put("video_height", snapshot.videoHeight)
                put("dropped_frames", snapshot.droppedFrames?.let(::JsonPrimitive) ?: JsonNull)
                put("decoder_dropped_frames", snapshot.decoderDroppedFrames?.let(::JsonPrimitive) ?: JsonNull)
                put("hardware_decoder", snapshot.hardwareDecoder?.let(::JsonPrimitive) ?: JsonNull)
                put("snapshot_count", samples)
            }
            if (written.compareAndSet(false, true)) Thread {
                val path = Path.of(output); Files.createDirectories(path.parent)
                Files.writeString(path, Json { prettyPrint = true }.encodeToString(JsonObject.serializer(), result))
            }.apply { name = "cinema-playback-probe"; start() }
        }
    }
}
