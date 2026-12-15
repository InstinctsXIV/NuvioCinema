package com.nuvio.app.features.search

import com.nuvio.app.features.catalog.CatalogTarget
import com.nuvio.app.features.home.HomeCatalogSection
import com.nuvio.app.features.home.MetaPreview
import kotlin.test.Test
import kotlin.test.assertEquals

class SearchTypeFilterTest {

    private fun section(key: String, vararg items: Pair<String, String>): HomeCatalogSection =
        HomeCatalogSection(
            key = key,
            title = key,
            subtitle = "Catalog",
            addonName = "Cinemeta",
            target = CatalogTarget.Addon(
                manifestUrl = "https://example.invalid/manifest.json",
                contentType = "movie",
                catalogId = key,
            ),
            items = items.map { (id, type) ->
                MetaPreview(id = id, type = type, name = id)
            },
        )

    @Test
    fun `filterSearchSectionsByType handles null ALL MOVIES and SERIES filters`() {
        val mixed = section("mixed", "m1" to "movie", "s1" to "series", "t1" to "tv")
        val moviesOnly = section("movies", "m2" to "movie")
        val seriesOnly = section("series", "s2" to "series")
        val sections = listOf(mixed, moviesOnly, seriesOnly)

        assertEquals(sections, filterSearchSectionsByType(sections, null))
        assertEquals(sections, filterSearchSectionsByType(sections, "ALL"))

        val filteredMovies = filterSearchSectionsByType(sections, "MOVIES")
        assertEquals(listOf("mixed", "movies"), filteredMovies.map { it.key })
        assertEquals(listOf("m1"), filteredMovies[0].items.map { it.id })
        assertEquals(listOf("m2"), filteredMovies[1].items.map { it.id })

        val filteredSeries = filterSearchSectionsByType(sections, "SERIES")
        assertEquals(listOf("mixed", "series"), filteredSeries.map { it.key })
        assertEquals(listOf("s1", "t1"), filteredSeries[0].items.map { it.id })
        assertEquals(listOf("s2"), filteredSeries[1].items.map { it.id })
    }
}
