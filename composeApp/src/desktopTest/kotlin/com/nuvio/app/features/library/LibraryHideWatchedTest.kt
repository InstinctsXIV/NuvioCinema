package com.nuvio.app.features.library

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class LibraryHideWatchedTest {

    private fun libItem(id: String, type: String = "movie", savedAt: Long = 100L): LibraryItem =
        LibraryItem(
            id = id,
            type = type,
            name = "Title $id",
            savedAtEpochMs = savedAt,
        )

    @Test
    fun `display settings round-trip hideWatched and decode legacy payloads as false`() {
        val state = LibraryDisplaySettingsUiState(
            layoutMode = LibraryLayoutMode.VERTICAL,
            sortOption = LibrarySortOption.TITLE_ASC,
            hideWatched = true,
        )
        val encoded = encodeLibraryDisplaySettings(state)
        val decoded = decodeLibraryDisplaySettings(encoded)
        assertEquals(state, decoded)

        val legacy = """{"layout_mode":"VERTICAL","sort_option":"TITLE_ASC"}"""
        val decodedLegacy = decodeLibraryDisplaySettings(legacy)
        assertEquals(LibraryLayoutMode.VERTICAL, decodedLegacy.layoutMode)
        assertEquals(LibrarySortOption.TITLE_ASC, decodedLegacy.sortOption)
        assertFalse(decodedLegacy.hideWatched)
    }

    @Test
    fun `filterWatchedLibrarySections hides watched items and drops empty sections`() {
        val sections = listOf(
            LibrarySection(
                type = "movie",
                displayTitle = "Movies",
                items = listOf(libItem("m1"), libItem("m2")),
            ),
            LibrarySection(
                type = "series",
                displayTitle = "Series",
                items = listOf(libItem("s1", type = "series")),
            ),
        )
        val watchedIds = setOf("m1", "s1")

        val unfiltered = filterWatchedLibrarySections(sections, hideWatched = false) { it.id in watchedIds }
        assertEquals(sections, unfiltered)

        val filtered = filterWatchedLibrarySections(sections, hideWatched = true) { it.id in watchedIds }
        assertEquals(1, filtered.size)
        assertEquals("movie", filtered.first().type)
        assertEquals(listOf("m2"), filtered.first().items.map { it.id })
    }

    @Test
    fun `vertical projection excludes watched items when hideWatched is enabled`() {
        val sections = listOf(
            LibrarySection(
                type = "movie",
                displayTitle = "Movies",
                items = listOf(
                    libItem("watched-movie", savedAt = 20L),
                    libItem("unwatched-movie", savedAt = 10L),
                ),
            ),
        )
        val projection = buildLibraryVerticalProjection(
            sections = sections,
            sourceMode = LibrarySourceMode.LOCAL,
            selectedSectionKey = null,
            selectedType = null,
            sortOption = LibrarySortOption.DEFAULT,
            hideWatched = true,
            isItemWatched = { it.id == "watched-movie" },
        )
        val projectedIds = projection.entries.map { it.item.id }
        assertEquals(listOf("unwatched-movie"), projectedIds)
        assertTrue(projection.entries.none { it.item.id == "watched-movie" })
    }

    @Test
    fun `saved library query filter matches title release year and genres`() {
        val inception = libItem("m1", type = "movie").copy(name = "Inception", releaseInfo = "2010", genres = listOf("Sci-Fi"))
        val darkKnight = libItem("m2", type = "movie").copy(name = "The Dark Knight", releaseInfo = "2008", genres = listOf("Action"))
        val anime = libItem("s1", type = "series").copy(name = "Attack on Titan", releaseInfo = "2013", genres = listOf("Animation"))
        val sections = listOf(
            LibrarySection(type = "movie", displayTitle = "Movies", items = listOf(inception, darkKnight)),
            LibrarySection(type = "series", displayTitle = "Series", items = listOf(anime)),
        )

        assertEquals(sections, filterLibrarySectionsByQuery(sections, "   "))

        val byTitle = filterLibrarySectionsByQuery(sections, "incept")
        assertEquals(1, byTitle.size)
        assertEquals(listOf("m1"), byTitle.first().items.map { it.id })

        val byGenre = filterLibrarySectionsByQuery(sections, "animation")
        assertEquals(1, byGenre.size)
        assertEquals(listOf("s1"), byGenre.first().items.map { it.id })

        val projection = buildLibraryVerticalProjection(
            sections = sections,
            sourceMode = LibrarySourceMode.LOCAL,
            selectedSectionKey = null,
            selectedType = null,
            sortOption = LibrarySortOption.DEFAULT,
            searchQuery = "2008",
        )
        assertEquals(listOf("m2"), projection.entries.map { it.item.id })
    }
}
