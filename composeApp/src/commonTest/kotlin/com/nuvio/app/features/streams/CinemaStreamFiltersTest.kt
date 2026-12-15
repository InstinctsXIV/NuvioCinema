package com.nuvio.app.features.streams
import kotlin.test.*
class CinemaStreamFiltersTest {
    private fun stream(filename: String? = null, description: String? = null, subtitles: List<StreamSubtitle> = emptyList()) =
        StreamItem(addonName="Test", addonId="test", description=description, behaviorHints=StreamBehaviorHints(filename=filename), externalSubtitles=subtitles)
    @Test fun qualitiesDoNotMatchNumbersInsideOtherTokens() {
        assertEquals("2160p / 4K",stream("Film.2160p.HEVC.mkv").cinemaQuality())
        assertEquals("1080p",stream("Film.1080p.mkv").cinemaQuality())
        assertEquals("Unknown",stream("Film.1720p.mkv").cinemaQuality())
    }
    @Test fun subtitlesAndDescriptionsAreNotTreatedAsAudioLanguages() {
        val item=stream(description="English subtitles",subtitles=listOf(StreamSubtitle("https://example.invalid/sub","en")))
        assertEquals(setOf("Unknown"),item.cinemaAudioLanguages())
        assertFalse(CinemaStreamFilter(language="English").matches(item))
        assertTrue(CinemaStreamFilter(language="Unknown").matches(item))
    }
    @Test fun explicitLanguageCodesAndResolutionTakePriorityOverFilename() {
        val item=stream("Film.720p.JPN.mkv").copy(clientResolve=StreamClientResolve(stream=StreamClientResolveStream(raw=StreamClientResolveRaw(parsed=StreamClientResolveParsed(resolution="2160p",languages=listOf("en_US"))))))
        assertEquals("2160p / 4K",item.cinemaQuality())
        assertEquals(setOf("English"),item.cinemaAudioLanguages())
    }
    @Test fun audioMetadataAndFilenameLanguagesCanMatchTogether() {
        val item=stream("Film.1080p.ENG.JPN.mkv")
        assertEquals(setOf("English","Japanese"),item.cinemaAudioLanguages())
        assertTrue(CinemaStreamFilter("1080p","Japanese").matches(item))
        assertFalse(CinemaStreamFilter("720p","Japanese").matches(item))
    }
}
