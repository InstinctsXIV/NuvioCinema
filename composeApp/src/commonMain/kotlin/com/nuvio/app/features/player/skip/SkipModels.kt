package com.nuvio.app.features.player.skip

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

data class SkipInterval(
    val startTime: Double,
    val endTime: Double,
    val type: String,
    val provider: String,
)

data class NextEpisodeInfo(
    val videoId: String,
    val season: Int,
    val episode: Int,
    val title: String,
    val thumbnail: String?,
    val overview: String?,
    val released: String?,
    val hasAired: Boolean,
    val isWatched: Boolean,
    val unairedMessage: String?,
)

enum class NextEpisodeThresholdMode {
    PERCENTAGE,
    MINUTES_BEFORE_END,
}

// --- IntroDb API response models ---

@Serializable
data class IntroDbSegmentsResponse(
    @SerialName("imdb_id") val imdbId: String? = null,
    @SerialName("season") val season: Int? = null,
    @SerialName("episode") val episode: Int? = null,
    @SerialName("intro") val intro: IntroDbSegment? = null,
    @SerialName("recap") val recap: IntroDbSegment? = null,
    @SerialName("outro") val outro: IntroDbSegment? = null,
    @SerialName("post_credits") val postCredits: IntroDbSegment? = null,
)

internal fun IntroDbSegmentsResponse.movieSkipIntervals(): List<SkipInterval> {
    val credits = outro.movieIntervalOrNull("movie-credits")
    val scene = postCredits.movieIntervalOrNull("post-credits")
    // End-credit skipping must stop before the post-credits scene, even if data overlaps.
    val safeCredits = if (credits != null && scene != null &&
        scene.startTime < credits.endTime && scene.endTime > credits.startTime
    ) {
        credits.copy(endTime = scene.startTime).takeIf { it.endTime > it.startTime }
    } else credits
    return listOfNotNull(safeCredits, scene)
}

private fun IntroDbSegment?.movieIntervalOrNull(type: String): SkipInterval? {
    if (this == null) return null
    val start = startSec ?: startMs?.let { it / 1000.0 } ?: return null
    val end = endSec ?: endMs?.let { it / 1000.0 } ?: return null
    if (!start.isFinite() || !end.isFinite() || start < 0 || end <= start) return null
    return SkipInterval(start, end, type, "introdb")
}

@Serializable
data class IntroDbSegment(
    @SerialName("start_sec") val startSec: Double? = null,
    @SerialName("end_sec") val endSec: Double? = null,
    @SerialName("start_ms") val startMs: Long? = null,
    @SerialName("end_ms") val endMs: Long? = null,
    @SerialName("confidence") val confidence: Double? = null,
    @SerialName("submission_count") val submissionCount: Int? = null,
    @SerialName("updated_at") val updatedAt: String? = null,
)

@Serializable
data class SubmitIntroRequest(
    @SerialName("imdb_id") val imdbId: String,
    @SerialName("season") val season: Int,
    @SerialName("episode") val episode: Int,
    @SerialName("start_sec") val startSec: Double,
    @SerialName("end_sec") val endSec: Double,
    @SerialName("start_ms") val startMs: Long,
    @SerialName("end_ms") val endMs: Long,
    @SerialName("segment_type") val segmentType: String,
)

// --- AniSkip API response models ---

@Serializable
data class AniSkipResponse(
    @SerialName("found") val found: Boolean = false,
    @SerialName("results") val results: List<AniSkipResult>? = null,
)

@Serializable
data class AniSkipResult(
    @SerialName("interval") val interval: AniSkipInterval,
    @SerialName("skipType") val skipType: String,
    @SerialName("skipId") val skipId: String? = null,
)

@Serializable
data class AniSkipInterval(
    @SerialName("startTime") val startTime: Double,
    @SerialName("endTime") val endTime: Double,
)

// --- Anime-Skip GraphQL API response models ---

@Serializable
data class AnimeSkipGraphqlResponse(
    @SerialName("data") val data: AnimeSkipData? = null,
)

@Serializable
data class AnimeSkipData(
    @SerialName("findShowsByExternalId") val findShowsByExternalId: List<AnimeSkipShow>? = null,
    @SerialName("findEpisodesByShowId") val findEpisodesByShowId: List<AnimeSkipEpisode>? = null,
)

@Serializable
data class AnimeSkipShow(
    @SerialName("id") val id: String,
)

@Serializable
data class AnimeSkipEpisode(
    @SerialName("season") val season: String? = null,
    @SerialName("number") val number: String? = null,
    @SerialName("timestamps") val timestamps: List<AnimeSkipTimestamp>? = null,
)

@Serializable
data class AnimeSkipTimestamp(
    @SerialName("at") val at: Double,
    @SerialName("type") val type: AnimeSkipTimestampType,
)

@Serializable
data class AnimeSkipTimestampType(
    @SerialName("name") val name: String,
)

// --- TheIntroDB v2 API response models ---

@Serializable
data class TheIntroDbResponse(
    @SerialName("tmdb_id") val tmdbId: Int? = null,
    @SerialName("type") val type: String? = null,
    @SerialName("season") val season: Int? = null,
    @SerialName("episode") val episode: Int? = null,
    @SerialName("intro") val intro: List<TheIntroDbSegment>? = null,
    @SerialName("recap") val recap: List<TheIntroDbSegment>? = null,
    @SerialName("credits") val credits: List<TheIntroDbSegment>? = null,
    @SerialName("preview") val preview: List<TheIntroDbSegment>? = null,
)

@Serializable
data class TheIntroDbSegment(
    @SerialName("start_ms") val startMs: Long? = null,
    @SerialName("end_ms") val endMs: Long? = null,
)

internal fun TheIntroDbResponse.toEpisodeSkipIntervals(): List<SkipInterval> {
    val result = mutableListOf<SkipInterval>()
    intro.firstFiniteInterval("intro")?.let(result::add)
    recap.firstFiniteInterval("recap")?.let(result::add)
    credits?.firstNotNullOfOrNull { seg ->
        val startMs = seg.startMs?.takeIf { it >= 0L } ?: return@firstNotNullOfOrNull null
        val start = startMs / 1000.0
        val end = seg.endMs?.let { it / 1000.0 } ?: Double.MAX_VALUE
        if (!start.isFinite() || (!end.isFinite() && end != Double.MAX_VALUE) || end <= start) {
            return@firstNotNullOfOrNull null
        }
        SkipInterval(startTime = start, endTime = end, type = "outro", provider = "theintrodb")
    }?.let(result::add)
    return result
}

internal fun TheIntroDbResponse.toMovieSkipIntervals(): List<SkipInterval> {
    val creditsInterval = credits?.firstNotNullOfOrNull { seg ->
        val startMs = seg.startMs?.takeIf { it >= 0L } ?: return@firstNotNullOfOrNull null
        val endMs = seg.endMs?.takeIf { it > startMs } ?: return@firstNotNullOfOrNull null
        SkipInterval(
            startTime = startMs / 1000.0,
            endTime = endMs / 1000.0,
            type = "movie-credits",
            provider = "theintrodb",
        )
    }
    return listOfNotNull(creditsInterval)
}

private fun List<TheIntroDbSegment>?.firstFiniteInterval(type: String): SkipInterval? =
    this?.firstNotNullOfOrNull { seg ->
        // TheIntroDB omits or nulls start_ms when a segment starts right at 0:00.
        val startMs = seg.startMs ?: 0L
        val endMs = seg.endMs ?: return@firstNotNullOfOrNull null
        if (startMs < 0L || endMs <= startMs) return@firstNotNullOfOrNull null
        SkipInterval(
            startTime = startMs / 1000.0,
            endTime = endMs / 1000.0,
            type = type,
            provider = "theintrodb",
        )
    }
