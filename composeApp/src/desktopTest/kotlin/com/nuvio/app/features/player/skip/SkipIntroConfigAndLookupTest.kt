package com.nuvio.app.features.player.skip

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNull
import kotlin.test.assertTrue

class SkipIntroConfigAndLookupTest {

    @Test
    fun introDbConfigDefaultsToPublicEndpointWhenLocalPropertiesOmitted() {
        assertTrue(IntroDbConfig.URL.isNotBlank())
        assertTrue(IntroDbConfig.URL.startsWith("https://"))
    }

    @Test
    fun fallsBackToContentImdbIdWhenVideoIdUsesTmdbOrCustomPrefix() {
        assertEquals(
            SkipIntervalLookup.Imdb("tt0903747", season = 1, episode = 2),
            resolveSkipIntervalLookup(
                videoId = "tmdb:1396:1:2",
                season = null,
                episode = null,
                fallbackImdbId = "tt0903747",
            ),
        )
        assertEquals(
            SkipIntervalLookup.Imdb("tt0903747", season = 3, episode = 5),
            resolveSkipIntervalLookup(
                videoId = "addon:custom-id",
                season = 3,
                episode = 5,
                fallbackImdbId = "tt0903747",
            ),
        )
    }

    @Test
    fun extractsTmdbSeriesLookupFromEpisodeOrContentId() {
        assertEquals(
            TmdbSeriesSkipLookup(tmdbId = 1396, season = 1, episode = 2),
            resolveTmdbSeriesSkipLookup(
                videoId = "tmdb:1396:1:2",
                contentId = "tmdb:1396",
                season = null,
                episode = null,
            ),
        )
        assertEquals(
            TmdbSeriesSkipLookup(tmdbId = 1396, season = 2, episode = 4),
            resolveTmdbSeriesSkipLookup(
                videoId = "1396:2:4",
                contentId = "tmdb:1396",
                season = null,
                episode = null,
            ),
        )
        assertNull(
            resolveTmdbSeriesSkipLookup(
                videoId = "tmdb:1396",
                contentId = null,
                season = 1,
                episode = null,
            ),
        )
    }

    @Test
    fun parsesTheIntroDbEpisodeSegmentsIncludingNullStartAndOpenEndedCredits() {
        val supermanEp5 = TheIntroDbResponse(
            tmdbId = 4303,
            type = "tv",
            season = 1,
            episode = 5,
            intro = listOf(TheIntroDbSegment(startMs = null, endMs = 65_000L)),
            recap = listOf(TheIntroDbSegment(startMs = 0L, endMs = 0L)),
            credits = listOf(TheIntroDbSegment(startMs = 1_250_000L, endMs = null)),
        ).toEpisodeSkipIntervals()

        assertEquals(
            listOf(
                SkipInterval(0.0, 65.0, "intro", "theintrodb"),
                SkipInterval(1250.0, Double.MAX_VALUE, "outro", "theintrodb"),
            ),
            supermanEp5,
        )

        val supermanEp4 = TheIntroDbResponse(
            tmdbId = 4303,
            type = "tv",
            season = 1,
            episode = 4,
            intro = listOf(TheIntroDbSegment(startMs = 5_000L, endMs = 65_000L)),
        ).toEpisodeSkipIntervals()
        assertEquals(
            listOf(SkipInterval(5.0, 65.0, "intro", "theintrodb")),
            supermanEp4,
        )
    }

    @Test
    fun parsesTheIntroDbMovieCreditsAndTmdbUrls() {
        val movie = TheIntroDbResponse(
            tmdbId = 603,
            type = "movie",
            credits = listOf(
                TheIntroDbSegment(startMs = 7_727_014L, endMs = null),
                TheIntroDbSegment(startMs = 7_727_014L, endMs = 7_900_000L),
            ),
        ).toMovieSkipIntervals()
        assertEquals(
            listOf(SkipInterval(7727.014, 7900.0, "movie-credits", "theintrodb")),
            movie,
        )

        assertEquals(4303, extractTmdbId("addon:foo", "tmdb:4303:1:4"))
        assertNull(extractTmdbId("tt0115378", "imdb:tt0115378"))
        assertEquals(
            "https://api.theintrodb.org/v2/media?imdb_id=tt0115378&season=1&episode=4",
            theIntroDbEpisodeUrl(imdbId = "tt0115378:1:4", tmdbId = 4303, season = 1, episode = 4),
        )
        assertEquals(
            "https://api.theintrodb.org/v2/media?tmdb_id=4303&season=1&episode=4",
            theIntroDbEpisodeUrl(imdbId = null, tmdbId = 4303, season = 1, episode = 4),
        )
        assertEquals(
            "https://api.theintrodb.org/v2/media?tmdb_id=603",
            theIntroDbMovieUrl(imdbId = null, tmdbId = 603),
        )
    }
}
