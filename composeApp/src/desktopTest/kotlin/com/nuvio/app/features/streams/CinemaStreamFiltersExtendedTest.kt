package com.nuvio.app.features.streams

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json

class CinemaStreamFiltersExtendedTest {

    private fun stream(
        name: String? = null,
        title: String? = null,
        description: String? = null,
        filename: String? = null,
        resolvedFilename: String? = null,
        isCached: Boolean? = null,
        debridCacheState: StreamDebridCacheState? = null,
        languages: List<String> = emptyList(),
        codec: String? = null,
        hdr: List<String> = emptyList(),
        videoSize: Long? = null,
        resolvedSize: Long? = null,
        badges: List<StreamBadge> = emptyList(),
    ): StreamItem = StreamItem(
        name = name,
        title = title,
        description = description,
        addonName = "TestAddon",
        addonId = "addon:test",
        badges = badges,
        behaviorHints = StreamBehaviorHints(filename = filename, videoSize = videoSize),
        clientResolve = if (resolvedFilename != null || isCached != null || resolvedSize != null || languages.isNotEmpty() || codec != null || hdr.isNotEmpty()) {
            StreamClientResolve(
                filename = resolvedFilename,
                isCached = isCached,
                stream = if (resolvedSize != null || languages.isNotEmpty() || codec != null || hdr.isNotEmpty()) {
                    StreamClientResolveStream(
                        raw = StreamClientResolveRaw(
                            size = resolvedSize,
                            parsed = StreamClientResolveParsed(
                                languages = languages,
                                codec = codec,
                                hdr = hdr,
                            ),
                        ),
                    )
                } else {
                    null
                },
            )
        } else {
            null
        },
        debridCacheStatus = debridCacheState?.let {
            StreamDebridCacheStatus(
                providerId = "rd",
                providerName = "RealDebrid",
                state = it,
            )
        },
    )

    @Test
    fun `quality parsing distinguishes real resolutions from sizes and counts`() {
        assertEquals("Unknown", stream(title = "Size: 480 MB | Seeders: 720").cinemaQuality())
        assertEquals("2160p / 4K", stream(title = "Movie.2160p.WEB-DL").cinemaQuality())
        assertEquals("2160p / 4K", stream(title = "Movie 4K Remux").cinemaQuality())
        assertEquals("2160p / 4K", stream(title = "Movie UHD BluRay").cinemaQuality())
        assertEquals("1440p", stream(title = "Clip.1440p.WEBRip").cinemaQuality())
        assertEquals("1080p", stream(title = "Show.S01E01.1080p.mkv").cinemaQuality())
        assertEquals("720p", stream(title = "Show.S01E01.720p.mkv").cinemaQuality())
        assertEquals("SD", stream(title = "Classic.480p.DVDRip.mkv").cinemaQuality())
    }

    @Test
    fun `audio language parsing avoids title false positives and detects Malay and English`() {
        assertEquals(setOf("Unknown"), stream(filename = "Devil.May.Cry.1080p.mkv").cinemaAudioLanguages())
        assertEquals(setOf("Unknown"), stream(filename = "Shang-Chi.2160p.mkv").cinemaAudioLanguages())

        assertTrue("Malay" in stream(filename = "Movie.1080p.Dual.Audio.Bahasa.Melayu.mkv").cinemaAudioLanguages())
        assertTrue("Malay" in stream(languages = listOf("may")).cinemaAudioLanguages())
        assertTrue("Malay" in stream(filename = "Movie.1080p.[may].mkv").cinemaAudioLanguages())

        val multi = stream(filename = "Movie.2025.1080p.ENG.MAY.mkv").cinemaAudioLanguages()
        assertTrue("English" in multi)
        assertTrue("Malay" in multi)
    }

    @Test
    fun `hdr and video codec parsing cover standard release tags`() {
        assertTrue("Dolby Vision" in stream(title = "Movie 2160p DV DoVi").cinemaHdrFormats())
        assertTrue("HDR10+" in stream(title = "Movie 2160p HDR10+").cinemaHdrFormats())
        assertTrue("HDR" in stream(title = "Movie 2160p HDR10").cinemaHdrFormats())
        assertEquals(setOf("SDR"), stream(title = "Movie 1080p BluRay").cinemaHdrFormats())

        assertEquals("AV1", stream(title = "Movie 1080p AV1").cinemaVideoCodec())
        assertEquals("HEVC / H.265", stream(title = "Movie 1080p x265 HEVC").cinemaVideoCodec())
        assertEquals("H.264 / AVC", stream(title = "Movie 1080p x264").cinemaVideoCodec())
        assertEquals("Unknown", stream(title = "Movie 1080p WEB").cinemaVideoCodec())
    }

    @Test
    fun `cached detection respects structured flags and release badges`() {
        assertTrue(stream(debridCacheState = StreamDebridCacheState.CACHED).cinemaIsCached())
        assertTrue(stream(isCached = true).cinemaIsCached())
        assertTrue(stream(name = "[RD+] Torrentio").cinemaIsCached())

        assertFalse(stream(name = "[RD+] Torrentio", isCached = false).cinemaIsCached())
        assertFalse(stream(title = "Movie uncached stream").cinemaIsCached())
        assertFalse(stream(debridCacheState = StreamDebridCacheState.NOT_CACHED).cinemaIsCached())
        assertFalse(stream(badges = listOf(StreamBadge(name = "Uncached"))).cinemaIsCached())
        assertFalse(stream(badges = listOf(StreamBadge(name = "Not Cached"))).cinemaIsCached())
    }

    @Test
    fun `stream filter serializes cleanly and matches combined criteria`() {
        val filter = CinemaStreamFilter(
            quality = "2160p / 4K",
            language = "Malay",
            hdr = "Dolby Vision",
            codec = "HEVC / H.265",
            cachedOnly = true,
        )
        val json = Json { ignoreUnknownKeys = true; encodeDefaults = true }
        val roundTripped = json.decodeFromString<CinemaStreamFilter>(json.encodeToString(filter))
        assertEquals(filter, roundTripped)

        val matching = stream(
            name = "[RD+] Torrentio",
            title = "Movie 2160p DoVi HEVC",
            filename = "Movie.2160p.DoVi.HEVC.[may].mkv",
            debridCacheState = StreamDebridCacheState.CACHED,
        )
        val nonMatching = stream(
            name = "Torrentio",
            title = "Movie 1080p x264 [eng]",
            debridCacheState = StreamDebridCacheState.NOT_CACHED,
        )
        assertTrue(filter.matches(matching))
        assertFalse(filter.matches(nonMatching))
    }

    @Test
    fun `file size extraction and sorting rank streams accurately`() {
        val smallCached = stream(name = "[RD+] Small", title = "Movie 720p 850 MB", debridCacheState = StreamDebridCacheState.CACHED)
        val medium = stream(name = "Medium", title = "Movie 1080p", videoSize = 4L * 1024L * 1024L * 1024L)
        val large4k = stream(name = "Large", title = "Movie 2160p 14.5 GB", resolvedSize = (14.5 * 1024 * 1024 * 1024).toLong())
        val unknownSize = stream(name = "Unknown", title = "Movie 1080p")

        assertEquals(850L * 1024L * 1024L, smallCached.cinemaFileSizeBytes())
        assertEquals(4L * 1024L * 1024L * 1024L, medium.cinemaFileSizeBytes())
        assertEquals((14.5 * 1024 * 1024 * 1024).toLong(), large4k.cinemaFileSizeBytes())

        val input = listOf(smallCached, unknownSize, large4k, medium)
        assertEquals(
            listOf("Large", "Unknown", "Medium", "[RD+] Small"),
            sortCinemaStreams(input, CinemaStreamSort.QUALITY).map { it.name },
        )
        assertEquals(
            listOf("Large", "Medium", "[RD+] Small", "Unknown"),
            sortCinemaStreams(input, CinemaStreamSort.SIZE_DESC).map { it.name },
        )
        assertEquals(
            listOf("[RD+] Small", "Medium", "Large", "Unknown"),
            sortCinemaStreams(input, CinemaStreamSort.SIZE_ASC).map { it.name },
        )
        assertEquals(
            "[RD+] Small",
            sortCinemaStreams(input, CinemaStreamSort.CACHED_FIRST).first().name,
        )

        val json = Json { ignoreUnknownKeys = true; encodeDefaults = true }
        val legacyFilter = json.decodeFromString<CinemaStreamFilter>("""{"quality":"1080p"}""")
        assertEquals(CinemaStreamSort.DEFAULT, legacyFilter.sort)
    }
}
