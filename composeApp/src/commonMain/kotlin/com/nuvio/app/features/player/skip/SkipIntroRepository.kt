package com.nuvio.app.features.player.skip

import com.nuvio.app.features.player.PlayerSettingsRepository
import com.nuvio.app.features.tmdb.TmdbService
import kotlinx.atomicfu.locks.SynchronizedObject
import kotlinx.atomicfu.locks.synchronized
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.async
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.withTimeoutOrNull

internal class BoundedLruCache<K, V>(private val maxEntries: Int = 256) {
    private val lock = SynchronizedObject()
    private val entries = LinkedHashMap<K, V>()

    fun get(key: K): V? = synchronized(lock) {
        entries.remove(key)?.also { entries[key] = it }
    }

    fun put(key: K, value: V) = synchronized(lock) {
        entries.remove(key)
        entries[key] = value
        while (entries.size > maxEntries) {
            val oldestKey = entries.keys.firstOrNull() ?: break
            entries.remove(oldestKey)
        }
    }

    fun clear() = synchronized(lock) {
        entries.clear()
    }
}

object SkipIntroRepository {

    private val cache = BoundedLruCache<String, List<SkipInterval>>(maxEntries = 256)
    private val animeSkipShowIdCache = BoundedLruCache<String, String>(maxEntries = 256)
    private const val NO_ID = "__none__"
    private const val PROVIDER_TIMEOUT_MS = 5_000L

    private val introDbConfigured: Boolean
        get() = IntroDbConfig.URL.isNotBlank()

    private suspend fun <T> withProviderTimeout(block: suspend () -> T): T? =
        withTimeoutOrNull(PROVIDER_TIMEOUT_MS) { block() }

    suspend fun getMovieSkipIntervals(
        contentId: String?,
        videoId: String?,
        requireSkipIntroEnabled: Boolean = true,
    ): List<SkipInterval> = coroutineScope {
        if (requireSkipIntroEnabled && !PlayerSettingsRepository.uiState.value.skipIntroEnabled) {
            return@coroutineScope emptyList()
        }
        val directTmdbId = extractTmdbId(contentId, videoId)
        val imdbId = withProviderTimeout {
            resolveMovieSkipImdbId(
                contentId, videoId,
                resolveTmdb = { TmdbService.tmdbToImdb(it, "movie") },
                resolveAnime = { source, id -> SimklIdResolver.resolveIds(source, id)?.imdb },
            )
        }
        if (imdbId == null && directTmdbId == null) return@coroutineScope emptyList()
        val cacheKey = if (imdbId != null) "movie:$imdbId" else "movie:tmdb:$directTmdbId"
        cache.get(cacheKey)?.let { return@coroutineScope it }
        val introDbDeferred = async {
            if (imdbId != null && introDbConfigured) {
                withProviderTimeout {
                    SkipIntroApi.getIntroDbMovieSegments(imdbId)?.movieSkipIntervals()
                }.orEmpty()
            } else {
                emptyList()
            }
        }
        val theIntroDbDeferred = async {
            fetchMovieFromTheIntroDb(imdbId = imdbId, tmdbId = directTmdbId)
        }
        val introDbResult = introDbDeferred.await()
        val theIntroDbResult = theIntroDbDeferred.await()
        val result = introDbResult.ifEmpty { theIntroDbResult }
        return@coroutineScope result.also { if (it.isNotEmpty()) cache.put(cacheKey, it) }
    }

    suspend fun getSkipIntervalsForTmdb(
        tmdbId: Int,
        season: Int,
        episode: Int,
        requireSkipIntroEnabled: Boolean = true,
    ): List<SkipInterval> = coroutineScope {
        if (tmdbId <= 0) return@coroutineScope emptyList()
        val settings = PlayerSettingsRepository.uiState.value
        if (requireSkipIntroEnabled && !settings.skipIntroEnabled) return@coroutineScope emptyList()

        val cacheKey = "tmdb:$tmdbId:$season:$episode"
        cache.get(cacheKey)?.let { return@coroutineScope it }

        val theIntroDbDeferred = async {
            withProviderTimeout {
                SkipIntroApi.getTheIntroDbEpisodeSegments(tmdbId = tmdbId, season = season, episode = episode)
                    ?.toEpisodeSkipIntervals()
                    .orEmpty()
            }.orEmpty()
        }
        val imdbDeferred = async {
            withProviderTimeout {
                TmdbService.tmdbToImdb(tmdbId, "series")?.takeIf { it.startsWith("tt", ignoreCase = true) }
            }
        }
        val resolvedImdbId = imdbDeferred.await()
        val result = if (resolvedImdbId != null) {
            mergeByPriority(
                getSkipIntervals(
                    imdbId = resolvedImdbId,
                    season = season,
                    episode = episode,
                    requireSkipIntroEnabled = requireSkipIntroEnabled,
                    tmdbId = tmdbId,
                ),
                theIntroDbDeferred.await(),
            )
        } else {
            theIntroDbDeferred.await()
        }
        return@coroutineScope result.also { if (it.isNotEmpty()) cache.put(cacheKey, it) }
    }

    suspend fun getSkipIntervals(
        imdbId: String?,
        season: Int,
        episode: Int,
        requireSkipIntroEnabled: Boolean = true,
        tmdbId: Int? = null,
    ): List<SkipInterval> = coroutineScope {
        if (imdbId == null && (tmdbId == null || tmdbId <= 0)) return@coroutineScope emptyList()
        val settings = PlayerSettingsRepository.uiState.value
        if (requireSkipIntroEnabled && !settings.skipIntroEnabled) return@coroutineScope emptyList()

        val cacheKey = if (imdbId != null) "$imdbId:$season:$episode" else "tmdb:$tmdbId:$season:$episode"
        cache.get(cacheKey)?.let { return@coroutineScope it }

        val introDbDeferred = async {
            if (imdbId != null && introDbConfigured) {
                withProviderTimeout { fetchFromIntroDb(imdbId, season, episode) }.orEmpty()
            } else emptyList()
        }
        val theIntroDbDeferred = async {
            fetchFromTheIntroDb(imdbId = imdbId, tmdbId = tmdbId, season = season, episode = episode)
        }
        // Resolve IMDB -> season-specific MAL/AniList via Simkl full_anime_seasons
        val simklIdsDeferred = async {
            if (imdbId != null) withProviderTimeout { SimklIdResolver.resolveIdsForImdbEpisode(imdbId, season, episode) } else null
        }
        val simklIds = simklIdsDeferred.await()
        val malId = simklIds?.mal
        val anilistId = simklIds?.anilist

        // Remap the TVDB episode number to the anime-entry-local episode number.
        val animeEpisode = if (simklIds != null) {
            val mapping = withProviderTimeout { SimklIdResolver.getEpisodeMapping(simklIds.simklId, simklIds.type) }.orEmpty()
            mapping.firstOrNull { it.tvdbSeason == season && it.tvdbEpisode == episode }
                ?.animeEpisode
                ?: episode
        } else episode

        val aniSkipDeferred = async {
            if (malId != null) withProviderTimeout { fetchFromAniSkip(malId, animeEpisode) }.orEmpty() else emptyList()
        }
        val animeSkipDeferred = async {
            if (anilistId != null) withProviderTimeout { fetchFromAnimeSkip(anilistId, animeEpisode, season = null) }.orEmpty() else emptyList()
        }

        return@coroutineScope mergeByPriority(
            introDbDeferred.await(),
            theIntroDbDeferred.await(),
            animeSkipDeferred.await(),
            aniSkipDeferred.await(),
        ).also { if (it.isNotEmpty()) cache.put(cacheKey, it) }
    }

    suspend fun getSkipIntervalsForMal(
        malId: String,
        episode: Int,
        requireSkipIntroEnabled: Boolean = true,
        imdbId: String? = null,
        imdbSeason: Int? = null,
        imdbEpisode: Int? = null,
    ): List<SkipInterval> = coroutineScope {
        val settings = PlayerSettingsRepository.uiState.value
        if (requireSkipIntroEnabled && !settings.skipIntroEnabled) return@coroutineScope emptyList()

        val cacheKey = "mal:$malId:$episode"
        cache.get(cacheKey)?.let { return@coroutineScope it }

        val aniSkipDeferred = async { withProviderTimeout { fetchFromAniSkip(malId, episode) }.orEmpty() }

        val simklIdsDeferred = async { withProviderTimeout { SimklIdResolver.resolveIds("mal", malId) } }
        val simklIds = simklIdsDeferred.await()
        val resolvedImdbId = imdbId ?: simklIds?.imdb
        val anilistId = simklIds?.anilist
        val animeSkipDeferred = async {
            if (anilistId != null) withProviderTimeout { fetchFromAnimeSkip(anilistId, episode, season = null) }.orEmpty() else emptyList()
        }

        val tvdbDeferred = async {
            if (resolvedImdbId != null && imdbSeason == null && simklIds != null) {
                withProviderTimeout { SimklIdResolver.resolveEpisodeTvdb("mal", malId, episode) }
            } else null
        }

        var introDb = emptyList<SkipInterval>()
        var theIntroDb = emptyList<SkipInterval>()
        if (resolvedImdbId != null) {
            val tvdb = tvdbDeferred.await()
            val introDbSeason = imdbSeason ?: tvdb?.first
            if (introDbSeason != null) {
                val introDbEpisode = imdbEpisode ?: tvdb?.second ?: episode
                val iDeferred = async {
                    if (introDbConfigured) withProviderTimeout { fetchFromIntroDb(resolvedImdbId, introDbSeason, introDbEpisode) }.orEmpty() else emptyList()
                }
                val tDeferred = async {
                    fetchFromTheIntroDb(imdbId = resolvedImdbId, tmdbId = null, season = introDbSeason, episode = introDbEpisode)
                }
                introDb = iDeferred.await()
                theIntroDb = tDeferred.await()
            }
        }

        return@coroutineScope mergeByPriority(
            introDb,
            theIntroDb,
            animeSkipDeferred.await(),
            aniSkipDeferred.await(),
        ).also { if (it.isNotEmpty()) cache.put(cacheKey, it) }
    }

    suspend fun getSkipIntervalsForKitsu(
        kitsuId: String,
        episode: Int,
        requireSkipIntroEnabled: Boolean = true,
        imdbId: String? = null,
        imdbSeason: Int? = null,
        imdbEpisode: Int? = null,
    ): List<SkipInterval> = coroutineScope {
        val settings = PlayerSettingsRepository.uiState.value
        if (requireSkipIntroEnabled && !settings.skipIntroEnabled) return@coroutineScope emptyList()

        val cacheKey = "kitsu:$kitsuId:$episode"
        cache.get(cacheKey)?.let { return@coroutineScope it }

        val simklIdsDeferred = async { withProviderTimeout { SimklIdResolver.resolveIds("kitsu", kitsuId) } }
        val simklIds = simklIdsDeferred.await()
        val malIdStr = simklIds?.mal
        val resolvedImdbId = imdbId ?: simklIds?.imdb
        val anilistId = simklIds?.anilist

        val aniSkipDeferred = async {
            if (malIdStr != null) withProviderTimeout { fetchFromAniSkip(malIdStr, episode) }.orEmpty() else emptyList()
        }
        val animeSkipDeferred = async {
            if (anilistId != null) withProviderTimeout { fetchFromAnimeSkip(anilistId, episode, season = null) }.orEmpty() else emptyList()
        }

        val tvdbDeferred = async {
            if (resolvedImdbId != null && imdbSeason == null && simklIds != null) {
                withProviderTimeout { SimklIdResolver.resolveEpisodeTvdb("kitsu", kitsuId, episode) }
            } else null
        }

        var introDb = emptyList<SkipInterval>()
        var theIntroDb = emptyList<SkipInterval>()
        if (resolvedImdbId != null) {
            val tvdb = tvdbDeferred.await()
            val introDbSeason = imdbSeason ?: tvdb?.first
            if (introDbSeason != null) {
                val introDbEpisode = imdbEpisode ?: tvdb?.second ?: episode
                val iDeferred = async {
                    if (introDbConfigured) withProviderTimeout { fetchFromIntroDb(resolvedImdbId, introDbSeason, introDbEpisode) }.orEmpty() else emptyList()
                }
                val tDeferred = async {
                    fetchFromTheIntroDb(imdbId = resolvedImdbId, tmdbId = null, season = introDbSeason, episode = introDbEpisode)
                }
                introDb = iDeferred.await()
                theIntroDb = tDeferred.await()
            }
        }

        return@coroutineScope mergeByPriority(
            introDb,
            theIntroDb,
            animeSkipDeferred.await(),
            aniSkipDeferred.await(),
        ).also { if (it.isNotEmpty()) cache.put(cacheKey, it) }
    }

    private fun mergeByPriority(vararg providerResults: List<SkipInterval>): List<SkipInterval> {
        val chosen = LinkedHashMap<String, SkipInterval>()
        for (result in providerResults) {
            for (interval in result) {
                val category = segmentCategory(interval.type) ?: continue
                if (category !in chosen) chosen[category] = interval
            }
        }
        return chosen.values.toList()
    }

    private suspend fun fetchFromIntroDb(imdbId: String, season: Int, episode: Int): List<SkipInterval> {
        return try {
            val data = SkipIntroApi.getIntroDbSegments(imdbId, season, episode)
            if (data == null) return emptyList()
            listOfNotNull(
                data.intro.toSkipIntervalOrNull("intro"),
                data.recap.toSkipIntervalOrNull("recap"),
                data.outro.toSkipIntervalOrNull("outro"),
            )
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            emptyList()
        }
    }

    private suspend fun fetchFromTheIntroDb(
        imdbId: String?,
        tmdbId: Int?,
        season: Int,
        episode: Int,
    ): List<SkipInterval> {
        if (imdbId != null) {
            val byImdb = withProviderTimeout {
                SkipIntroApi.getTheIntroDbEpisodeSegments(imdbId = imdbId, season = season, episode = episode)
                    ?.toEpisodeSkipIntervals()
                    .orEmpty()
            }.orEmpty()
            if (byImdb.isNotEmpty()) return byImdb
        }
        if (tmdbId != null && tmdbId > 0) {
            return withProviderTimeout {
                SkipIntroApi.getTheIntroDbEpisodeSegments(tmdbId = tmdbId, season = season, episode = episode)
                    ?.toEpisodeSkipIntervals()
                    .orEmpty()
            }.orEmpty()
        }
        return emptyList()
    }

    private suspend fun fetchMovieFromTheIntroDb(
        imdbId: String?,
        tmdbId: Int?,
    ): List<SkipInterval> {
        if (imdbId != null) {
            val byImdb = withProviderTimeout {
                SkipIntroApi.getTheIntroDbMovieSegments(imdbId = imdbId)
                    ?.toMovieSkipIntervals()
                    .orEmpty()
            }.orEmpty()
            if (byImdb.isNotEmpty()) return byImdb
        }
        if (tmdbId != null && tmdbId > 0) {
            return withProviderTimeout {
                SkipIntroApi.getTheIntroDbMovieSegments(tmdbId = tmdbId)
                    ?.toMovieSkipIntervals()
                    .orEmpty()
            }.orEmpty()
        }
        return emptyList()
    }

    private fun IntroDbSegment?.toSkipIntervalOrNull(type: String): SkipInterval? {
        if (this == null) return null
        val start = startSec ?: startMs?.let { it / 1000.0 }
        val end = endSec ?: endMs?.let { it / 1000.0 }
        if (start == null || end == null || !start.isFinite() || !end.isFinite() || start < 0 || end <= start) return null
        return SkipInterval(startTime = start, endTime = end, type = type, provider = "introdb")
    }

    private suspend fun fetchFromAniSkip(malId: String, episode: Int): List<SkipInterval> {
        return try {
            val response = SkipIntroApi.getAniSkipTimes(malId, episode)
            if (response == null) return emptyList()
            if (!response.found) return emptyList()
            response.results?.map { result ->
                SkipInterval(
                    startTime = result.interval.startTime,
                    endTime = result.interval.endTime,
                    type = result.skipType,
                    provider = "aniskip",
                )
            } ?: emptyList()
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            emptyList()
        }
    }

    private suspend fun fetchFromAnimeSkip(anilistId: String, episode: Int, season: Int?): List<SkipInterval> {
        val settings = PlayerSettingsRepository.uiState.value
        val clientId = settings.animeSkipClientId.trim()
        if (clientId.isBlank()) return emptyList()
        if (!settings.animeSkipEnabled) return emptyList()

        return try {
            val showIds = resolveAnimeSkipShowIds(anilistId, clientId)
            if (showIds.isEmpty()) return emptyList()

            for (showId in showIds) {
                val query = "{ findEpisodesByShowId(showId: \"$showId\") { season number timestamps { at type { name } } } }"
                val response = SkipIntroApi.queryAnimeSkip(clientId, query) ?: continue
                val episodes = response.data?.findEpisodesByShowId ?: continue

                val targetEpisode = episodes.firstOrNull { ep ->
                    ep.number?.toIntOrNull() == episode &&
                        (season == null || ep.season?.toIntOrNull() == season)
                } ?: continue

                val sorted = (targetEpisode.timestamps ?: continue).sortedBy { it.at }
                val result = sorted.mapIndexedNotNull { i, ts ->
                    val endTime = sorted.getOrNull(i + 1)?.at ?: Double.MAX_VALUE
                    val type = when (ts.type.name.lowercase()) {
                        "intro", "new intro" -> "op"
                        "credits", "new credits" -> "ed"
                        "mixed intro" -> "mixed-op"
                        "mixed credits" -> "mixed-ed"
                        "recap" -> "recap"
                        else -> return@mapIndexedNotNull null
                    }
                    SkipInterval(startTime = ts.at, endTime = endTime, type = type, provider = "animeskip")
                }
                if (result.isNotEmpty()) return result
            }
            emptyList()
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            emptyList()
        }
    }

    private suspend fun resolveAnimeSkipShowIds(anilistId: String, clientId: String): List<String> {
        animeSkipShowIdCache.get(anilistId)?.let { cached ->
            return if (cached == NO_ID) emptyList() else listOf(cached)
        }
        val query = "{ findShowsByExternalId(service: ANILIST, serviceId: \"$anilistId\") { id } }"
        val response = try {
            SkipIntroApi.queryAnimeSkip(clientId, query)
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            null
        }
        val showIds = response?.data?.findShowsByExternalId?.map { it.id } ?: emptyList()

        if (showIds.size == 1) animeSkipShowIdCache.put(anilistId, showIds[0])
        else if (response?.data != null && showIds.isEmpty()) animeSkipShowIdCache.put(anilistId, NO_ID)
        return showIds
    }

    suspend fun submitIntro(
        imdbId: String,
        season: Int,
        episode: Int,
        startSec: Double,
        endSec: Double,
        segmentType: String,
    ): Boolean {
        val settings = PlayerSettingsRepository.uiState.value
        val apiKey = settings.introDbApiKey.trim()
        if (!settings.introSubmitEnabled || apiKey.isBlank()) return false

        val request = SubmitIntroRequest(
            imdbId = imdbId,
            season = season,
            episode = episode,
            startSec = startSec,
            endSec = endSec,
            startMs = (startSec * 1000).toLong(),
            endMs = (endSec * 1000).toLong(),
            segmentType = segmentType,
        )

        return SkipIntroApi.submitIntro(apiKey, request)
    }

    suspend fun verifyIntroDbApiKey(apiKey: String): Boolean {
        return SkipIntroApi.verifyIntroDbApiKey(apiKey)
    }

    fun clearCache() {
        cache.clear()
        animeSkipShowIdCache.clear()
        SimklIdResolver.clearCache()
    }
}

internal suspend fun resolveMovieSkipImdbId(
    contentId: String?,
    videoId: String?,
    resolveTmdb: suspend (Int) -> String?,
    resolveAnime: suspend (String, String) -> String?,
): String? {
    val ids = listOfNotNull(contentId, videoId).map(String::trim).distinct()
    val imdbPattern = Regex("tt[0-9]+")
    ids.map { it.substringBefore(':') }.firstOrNull { imdbPattern.matches(it) }?.let { return it }
    return ids.firstNotNullOfOrNull { id ->
        val parts = id.split(':')
        val value = parts.getOrNull(1)?.takeIf { it.isNotEmpty() && it.all(Char::isDigit) }
            ?: return@firstNotNullOfOrNull null
        when (parts.first().lowercase()) {
            "tmdb" -> value.toIntOrNull()?.takeIf { it > 0 }?.let { resolveTmdb(it) }
            "mal", "kitsu" -> resolveAnime(parts.first().lowercase(), value)
            else -> null
        }?.trim()?.takeIf { imdbPattern.matches(it) }
    }
}

internal fun extractTmdbId(vararg candidates: String?): Int? {
    for (candidate in candidates) {
        val trimmed = candidate?.trim()?.takeIf(String::isNotEmpty) ?: continue
        val parts = trimmed.split(':')
        if (!parts.firstOrNull().equals("tmdb", ignoreCase = true)) continue
        val tmdbId = parts.getOrNull(1)?.toIntOrNull()?.takeIf { it > 0 }
        if (tmdbId != null) return tmdbId
    }
    return null
}

internal fun segmentCategory(type: String): String? = when (type.lowercase()) {
    "intro", "op", "mixed-op" -> "opening"
    "outro", "ed", "mixed-ed", "credits", "ending" -> "ending"
    "recap" -> "recap"
    else -> null
}
