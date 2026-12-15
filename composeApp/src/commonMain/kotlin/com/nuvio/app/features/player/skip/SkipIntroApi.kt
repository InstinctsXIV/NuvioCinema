package com.nuvio.app.features.player.skip

import com.nuvio.app.features.addons.httpGetText
import com.nuvio.app.features.addons.httpPostJsonWithHeaders
import kotlinx.serialization.json.Json
import kotlinx.coroutines.CancellationException

internal object SkipIntroApi {

    private val json = Json { ignoreUnknownKeys = true; isLenient = true }

    private const val ANISKIP_BASE = "https://api.aniskip.com/v2/"
    private const val ANIMESKIP_BASE = "https://api.anime-skip.com/"
    internal const val THEINTRODB_BASE = "https://api.theintrodb.org/v2"

    // --- IntroDb ---

    suspend fun getIntroDbMovieSegments(imdbId: String): IntroDbSegmentsResponse? {
        val baseUrl = IntroDbConfig.URL.trimEnd('/')
        if (baseUrl.isBlank()) return null
        return try {
            val text = httpGetText(introDbMovieSegmentsUrl(baseUrl, imdbId))
            json.decodeFromString<IntroDbSegmentsResponse>(text)
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            null
        }
    }

    suspend fun getIntroDbSegments(
        imdbId: String,
        season: Int,
        episode: Int,
    ): IntroDbSegmentsResponse? {
        val baseUrl = IntroDbConfig.URL.trimEnd('/')
        if (baseUrl.isBlank()) return null
        val url = "$baseUrl/segments?imdb_id=$imdbId&season=$season&episode=$episode"
        return try {
            val text = httpGetText(url)
            json.decodeFromString<IntroDbSegmentsResponse>(text)
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            null
        }
    }

    suspend fun submitIntro(
        apiKey: String,
        request: SubmitIntroRequest,
    ): Boolean {
        val baseUrl = IntroDbConfig.URL.trimEnd('/')
        if (baseUrl.isBlank() || apiKey.isBlank()) return false
        val url = "$baseUrl/submit"
        val body = json.encodeToString(SubmitIntroRequest.serializer(), request)
        val headers = mapOf(
            "Authorization" to "Bearer $apiKey",
            "Content-Type" to "application/json"
        )
        return try {
            val response = com.nuvio.app.features.addons.httpRequestRaw(
                method = "POST",
                url = url,
                headers = headers,
                body = body
            )
            response.status == 200 || response.status == 201
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            false
        }
    }

    suspend fun verifyIntroDbApiKey(apiKey: String): Boolean {
        val baseUrl = IntroDbConfig.URL.trimEnd('/')
        if (baseUrl.isBlank() || apiKey.isBlank()) return false
        val url = "$baseUrl/submit"
        val headers = mapOf(
            "Authorization" to "Bearer $apiKey",
            "Content-Type" to "application/json"
        )
        return try {
            val response = com.nuvio.app.features.addons.httpRequestRaw(
                method = "POST",
                url = url,
                headers = headers,
                body = "{}"
            )
            
            // 400 means Auth passed but payload was empty/invalid -> Key is Valid
            if (response.status == 400) return true
            
            // 200/201 would also mean valid (though unexpected with empty body)
            if (response.status == 200 || response.status == 201) return true
            
            // Explicitly handle auth failures
            if (response.status == 401 || response.status == 403) return false
            
            false
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            false
        }
    }

    // --- AniSkip ---

    suspend fun getAniSkipTimes(
        malId: String,
        episode: Int,
    ): AniSkipResponse? {
        val types = "types=op&types=ed&types=recap&types=mixed-op&types=mixed-ed"
        val url = "${ANISKIP_BASE}skip-times/$malId/$episode?$types&episodeLength=0"
        return try {
            val text = httpGetText(url)
            json.decodeFromString<AniSkipResponse>(text)
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            null
        }
    }

    // --- Anime-Skip GraphQL ---

    suspend fun queryAnimeSkip(clientId: String, graphqlQuery: String): AnimeSkipGraphqlResponse? {
        val body = json.encodeToString(
            kotlinx.serialization.json.JsonObject.serializer(),
            kotlinx.serialization.json.buildJsonObject {
                put("query", kotlinx.serialization.json.JsonPrimitive(graphqlQuery))
            }
        )
        val headers = mapOf(
            "X-Client-ID" to clientId,
            "Content-Type" to "application/json",
        )
        return try {
            val text = httpPostJsonWithHeaders(ANIMESKIP_BASE + "graphql", body, headers)
            json.decodeFromString<AnimeSkipGraphqlResponse>(text)
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            null
        }
    }

    // --- TheIntroDB v2 ---

    suspend fun getTheIntroDbEpisodeSegments(
        imdbId: String? = null,
        tmdbId: Int? = null,
        season: Int,
        episode: Int,
    ): TheIntroDbResponse? {
        val url = theIntroDbEpisodeUrl(imdbId = imdbId, tmdbId = tmdbId, season = season, episode = episode)
            ?: return null
        return try {
            val text = httpGetText(url)
            json.decodeFromString<TheIntroDbResponse>(text)
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            null
        }
    }

    suspend fun getTheIntroDbMovieSegments(
        imdbId: String? = null,
        tmdbId: Int? = null,
    ): TheIntroDbResponse? {
        val url = theIntroDbMovieUrl(imdbId = imdbId, tmdbId = tmdbId) ?: return null
        return try {
            val text = httpGetText(url)
            json.decodeFromString<TheIntroDbResponse>(text)
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            null
        }
    }
}

internal fun introDbMovieSegmentsUrl(baseUrl: String, imdbId: String): String =
    "${baseUrl.trimEnd('/')}/segments?imdb_id=$imdbId&is_movie=true"

internal fun theIntroDbEpisodeUrl(
    imdbId: String? = null,
    tmdbId: Int? = null,
    season: Int,
    episode: Int,
): String? {
    val idParam = theIntroDbIdQueryParam(imdbId = imdbId, tmdbId = tmdbId) ?: return null
    return "${SkipIntroApi.THEINTRODB_BASE}/media?$idParam&season=$season&episode=$episode"
}

internal fun theIntroDbMovieUrl(
    imdbId: String? = null,
    tmdbId: Int? = null,
): String? {
    val idParam = theIntroDbIdQueryParam(imdbId = imdbId, tmdbId = tmdbId) ?: return null
    return "${SkipIntroApi.THEINTRODB_BASE}/media?$idParam"
}

private fun theIntroDbIdQueryParam(imdbId: String?, tmdbId: Int?): String? {
    val cleanImdb = imdbId?.trim()?.substringBefore(':')?.takeIf { it.startsWith("tt", ignoreCase = true) }
    if (cleanImdb != null) return "imdb_id=$cleanImdb"
    if (tmdbId != null && tmdbId > 0) return "tmdb_id=$tmdbId"
    return null
}
