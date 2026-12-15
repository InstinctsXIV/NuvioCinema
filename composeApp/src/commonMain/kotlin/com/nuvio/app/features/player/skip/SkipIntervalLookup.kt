package com.nuvio.app.features.player.skip

internal sealed interface SkipIntervalLookup {
    data class Imdb(val imdbId: String, val season: Int, val episode: Int) : SkipIntervalLookup
    data class Mal(val malId: String, val episode: Int) : SkipIntervalLookup
    data class Kitsu(val kitsuId: String, val episode: Int) : SkipIntervalLookup
}

internal data class TmdbSeriesSkipLookup(
    val tmdbId: Int,
    val season: Int,
    val episode: Int,
)

internal fun resolveSkipIntervalLookup(
    videoId: String?,
    season: Int?,
    episode: Int?,
    fallbackImdbId: String? = null,
): SkipIntervalLookup? {
    val normalizedId = videoId?.trim()?.takeIf(String::isNotEmpty)
    val parts = normalizedId?.split(':').orEmpty()

    return when {
        normalizedId != null && normalizedId.startsWith("mal:", ignoreCase = true) -> {
            val malId = parts.getOrNull(1)?.takeIf(String::isNotBlank) ?: return null
            val embeddedEpisode = parts.takeIf { it.size >= 3 }?.lastOrNull()?.toIntOrNull()
            val resolvedEpisode = episode ?: embeddedEpisode ?: return null
            SkipIntervalLookup.Mal(malId = malId, episode = resolvedEpisode)
        }

        normalizedId != null && normalizedId.startsWith("kitsu:", ignoreCase = true) -> {
            val kitsuId = parts.getOrNull(1)?.takeIf(String::isNotBlank) ?: return null
            val embeddedEpisode = parts.takeIf { it.size >= 3 }?.lastOrNull()?.toIntOrNull()
            val resolvedEpisode = episode ?: embeddedEpisode ?: return null
            SkipIntervalLookup.Kitsu(kitsuId = kitsuId, episode = resolvedEpisode)
        }

        parts.firstOrNull()?.startsWith("tt", ignoreCase = true) == true -> {
            val resolvedSeason = season ?: parts.getOrNull(1)?.toIntOrNull() ?: return null
            val resolvedEpisode = episode ?: parts.getOrNull(2)?.toIntOrNull() ?: return null
            SkipIntervalLookup.Imdb(
                imdbId = parts.first(),
                season = resolvedSeason,
                episode = resolvedEpisode,
            )
        }

        else -> {
            val cleanImdb = fallbackImdbId?.trim()?.substringBefore(':')
                ?.takeIf { it.startsWith("tt", ignoreCase = true) }
                ?: return null
            val embeddedSeason = parts.takeIf { it.size >= 3 }?.getOrNull(parts.size - 2)?.toIntOrNull()
            val embeddedEpisode = parts.takeIf { it.size >= 3 }?.lastOrNull()?.toIntOrNull()
            val resolvedSeason = (season ?: embeddedSeason)?.takeIf { it > 0 } ?: return null
            val resolvedEpisode = (episode ?: embeddedEpisode)?.takeIf { it > 0 } ?: return null
            SkipIntervalLookup.Imdb(
                imdbId = cleanImdb,
                season = resolvedSeason,
                episode = resolvedEpisode,
            )
        }
    }
}

internal fun resolveTmdbSeriesSkipLookup(
    videoId: String?,
    contentId: String?,
    season: Int?,
    episode: Int?,
): TmdbSeriesSkipLookup? {
    val videoParts = videoId?.trim()?.takeIf(String::isNotEmpty)?.split(':').orEmpty()
    val candidates = listOfNotNull(videoId, contentId).map(String::trim).filter(String::isNotEmpty)
    for (candidate in candidates) {
        val parts = candidate.split(':')
        if (!parts.firstOrNull().equals("tmdb", ignoreCase = true)) continue
        val tmdbId = parts.getOrNull(1)?.toIntOrNull()?.takeIf { it > 0 } ?: continue
        val resolvedSeason = (
            season
                ?: parts.getOrNull(2)?.toIntOrNull()
                ?: videoParts.takeIf { it.size >= 3 }?.getOrNull(videoParts.size - 2)?.toIntOrNull()
            )?.takeIf { it > 0 } ?: continue
        val resolvedEpisode = (
            episode
                ?: parts.getOrNull(3)?.toIntOrNull()
                ?: videoParts.takeIf { it.size >= 3 }?.lastOrNull()?.toIntOrNull()
            )?.takeIf { it > 0 } ?: continue
        return TmdbSeriesSkipLookup(
            tmdbId = tmdbId,
            season = resolvedSeason,
            episode = resolvedEpisode,
        )
    }
    return null
}
