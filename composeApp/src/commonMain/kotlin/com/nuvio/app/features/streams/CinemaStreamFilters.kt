package com.nuvio.app.features.streams

import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.serialization.Serializable
import kotlinx.serialization.decodeFromString
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json

@Serializable
internal enum class CinemaStreamSort(val label: String) {
    DEFAULT("Default"),
    QUALITY("Quality"),
    SIZE_DESC("Size (largest)"),
    SIZE_ASC("Size (smallest)"),
    CACHED_FIRST("Cached first"),
}

@Serializable
internal data class CinemaStreamFilter(
    val quality: String? = null,
    val language: String? = null,
    val hdr: String? = null,
    val codec: String? = null,
    val cachedOnly: Boolean = false,
    val sort: CinemaStreamSort = CinemaStreamSort.DEFAULT,
) {
    val hasActiveFilters: Boolean
        get() = quality != null || language != null || hdr != null || codec != null || cachedOnly

    fun matches(stream: StreamItem): Boolean =
        (quality == null || quality == stream.cinemaQuality()) &&
            (language == null || language in stream.cinemaAudioLanguages()) &&
            (hdr == null || hdr in stream.cinemaHdrFormats()) &&
            (codec == null || codec == stream.cinemaVideoCodec()) &&
            (!cachedOnly || stream.cinemaIsCached())
}

internal object CinemaStreamFilterRepository {
    private val json = Json { ignoreUnknownKeys = true; encodeDefaults = true }
    private var hasLoaded = false
    private val _state = MutableStateFlow(CinemaStreamFilter())
    val state: StateFlow<CinemaStreamFilter> = _state.asStateFlow()

    fun ensureLoaded() {
        if (hasLoaded) return
        loadFromDisk()
    }

    fun onProfileChanged() {
        loadFromDisk()
    }

    fun update(filter: CinemaStreamFilter) {
        ensureLoaded()
        if (_state.value == filter) return
        _state.value = filter
        CinemaStreamFilterStorage.savePayload(json.encodeToString(filter))
    }

    fun load(): CinemaStreamFilter {
        ensureLoaded()
        return _state.value
    }

    fun save(filter: CinemaStreamFilter) = update(filter)

    fun clearLocalState() {
        hasLoaded = false
        _state.value = CinemaStreamFilter()
    }

    private fun loadFromDisk() {
        hasLoaded = true
        val payload = CinemaStreamFilterStorage.loadPayload()?.trim().orEmpty()
        _state.value = if (payload.isEmpty()) {
            CinemaStreamFilter()
        } else {
            runCatching { json.decodeFromString<CinemaStreamFilter>(payload) }
                .getOrDefault(CinemaStreamFilter())
        }
    }
}

private val parsedQualityPattern = Regex("(?i)(?<![a-z0-9])(2160p?|4k|uhd|1440p?|1080[pi]?|720p?|576p?|480p?)(?![a-z0-9])")
private val textQualityPattern = Regex("(?i)(?<![a-z0-9])(2160p|4k|uhd|1440p|1080[pi]|720p|576[pi]|480[pi])(?![a-z0-9])")

private fun mapQualityToken(token: String?): String =
    when (token?.lowercase()?.removeSuffix("p")?.removeSuffix("i")) {
        "2160", "4k", "uhd" -> "2160p / 4K"
        "1440" -> "1440p"
        "1080" -> "1080p"
        "720" -> "720p"
        "576", "480" -> "SD"
        else -> "Unknown"
    }

internal fun StreamItem.cinemaQuality(): String {
    val parsed = clientResolve?.stream?.raw?.parsed?.resolution?.trim()?.takeIf { it.isNotEmpty() }
    if (parsed != null) {
        val mapped = mapQualityToken(parsedQualityPattern.find(parsed)?.value)
        if (mapped != "Unknown") return mapped
    }
    val text = listOfNotNull(behaviorHints.filename, clientResolve?.filename, name, title, description).joinToString(" ")
    return mapQualityToken(textQualityPattern.find(text)?.value)
}

private data class AudioLanguageSpec(
    val label: String,
    val isoCodes: List<String>,
    val fullNames: List<String>,
    val multiWordPhrases: List<String> = emptyList(),
)

private val audioSpecs = listOf(
    AudioLanguageSpec("English", listOf("en", "eng"), listOf("english")),
    AudioLanguageSpec("Malay", listOf("ms", "msa", "may"), listOf("malay"), listOf("bahasa melayu")),
    AudioLanguageSpec("Chinese", listOf("zh", "zho", "chi"), listOf("chinese", "mandarin", "cantonese")),
    AudioLanguageSpec("Japanese", listOf("ja", "jpn"), listOf("japanese")),
    AudioLanguageSpec("Korean", listOf("ko", "kor"), listOf("korean")),
    AudioLanguageSpec("Hindi", listOf("hi", "hin"), listOf("hindi")),
    AudioLanguageSpec("Tamil", listOf("ta", "tam"), listOf("tamil")),
    AudioLanguageSpec("Spanish", listOf("es", "spa"), listOf("spanish", "castellano")),
    AudioLanguageSpec("French", listOf("fr", "fra", "fre"), listOf("french")),
    AudioLanguageSpec("German", listOf("de", "deu", "ger"), listOf("german")),
    AudioLanguageSpec("Portuguese", listOf("pt", "por"), listOf("portuguese")),
    AudioLanguageSpec("Italian", listOf("it", "ita"), listOf("italian")),
    AudioLanguageSpec("Russian", listOf("ru", "rus"), listOf("russian")),
    AudioLanguageSpec("Arabic", listOf("ar", "ara"), listOf("arabic")),
    AudioLanguageSpec("Indonesian", listOf("id", "ind"), listOf("indonesian"), listOf("bahasa indonesia")),
    AudioLanguageSpec("Thai", listOf("th", "tha"), listOf("thai")),
)

private val releaseTagAnchorPattern = Regex(
    "(?i)(?<![a-z0-9])(2160p|1440p|1080[pi]|720p|576[pi]|480[pi]|4k|uhd|bluray|blu-ray|bdrip|remux|web-?dl|webrip|hdtv|x264|x265|h\\.?264|h\\.?265|hevc|av1|ddp|dts|atmos|aac|flac|dual|multi)(?![a-z0-9])",
)
private val bracketTagPattern = Regex("\\[([^\\]]+)\\]|\\(([^)]+)\\)")
private val filenameSeparatorPattern = Regex("[._-]+")
private val nonAlnumSplitPattern = Regex("[^a-z0-9]+")

internal fun StreamItem.cinemaAudioLanguages(): Set<String> {
    // Subtitle metadata is deliberately excluded: it says nothing about audio.
    val explicit = clientResolve?.stream?.raw?.parsed?.languages.orEmpty().map { it.trim() }.filter { it.isNotEmpty() }
    if (explicit.isNotEmpty()) {
        return explicit.mapTo(linkedSetOf()) { raw ->
            val normalized = raw.lowercase().replace('_', '-')
            val base = normalized.substringBefore('-')
            audioSpecs.firstOrNull { spec ->
                base in spec.isoCodes || normalized in spec.fullNames || normalized in spec.multiWordPhrases
            }?.label ?: raw.trim().lowercase()
        }
    }
    // Free-form descriptions can include subtitle languages. Only infer audio from release filenames.
    val file = behaviorHints.filename ?: clientResolve?.filename ?: clientResolve?.stream?.raw?.filename ?: return setOf("Unknown")
    val lowerFile = file.lowercase()
    val spacedFile = lowerFile.replace(filenameSeparatorPattern, " ")
    val allTokens = lowerFile.split(nonAlnumSplitPattern).filter { it.isNotEmpty() }.toSet()
    val bracketTokens = bracketTagPattern.findAll(lowerFile)
        .flatMap { match -> (match.groupValues[1] + " " + match.groupValues[2]).split(nonAlnumSplitPattern).asSequence() }
        .filter { it.isNotEmpty() }
        .toSet()
    val tailTokens = releaseTagAnchorPattern.find(lowerFile)?.let { match ->
        lowerFile.substring(match.range.last + 1).split(nonAlnumSplitPattern).filter { it.isNotEmpty() }.toSet()
    }.orEmpty()
    val tagTokens = bracketTokens + tailTokens

    return audioSpecs.filter { spec ->
        spec.multiWordPhrases.any { phrase -> spacedFile.contains(phrase) } ||
            spec.fullNames.any { name -> name in allTokens } ||
            spec.isoCodes.any { code -> code.length >= 3 && code in tagTokens }
    }.mapTo(linkedSetOf()) { it.label }.ifEmpty { setOf("Unknown") }
}

private val dvPattern = Regex("(?i)(?<![a-z0-9])(dv|dovi|dolby[.\\s-]?vision)(?![a-z0-9])")
private val hdr10PlusPattern = Regex("(?i)(?<![a-z0-9])(hdr10\\+|hdr10plus)(?![a-z0-9])")
private val hdrPattern = Regex("(?i)(?<![a-z0-9])(hdr10(?!\\+|plus)|hdr|hlg)(?![a-z0-9])")

internal fun StreamItem.cinemaHdrFormats(): Set<String> {
    val parsedHdr = clientResolve?.stream?.raw?.parsed?.hdr.orEmpty().joinToString(" ")
    val text = listOfNotNull(parsedHdr, behaviorHints.filename, clientResolve?.filename, name, title, description).joinToString(" ")
    val formats = linkedSetOf<String>()
    if (dvPattern.containsMatchIn(text)) formats += "Dolby Vision"
    if (hdr10PlusPattern.containsMatchIn(text)) formats += "HDR10+"
    if (hdrPattern.containsMatchIn(text)) formats += "HDR"
    return formats.ifEmpty { setOf("SDR") }
}

private val av1Pattern = Regex("(?i)(?<![a-z0-9])av0?1(?![a-z0-9])")
private val hevcPattern = Regex("(?i)(?<![a-z0-9])(hevc|h\\.?265|x265)(?![a-z0-9])")
private val avcPattern = Regex("(?i)(?<![a-z0-9])(avc|h\\.?264|x264)(?![a-z0-9])")

internal fun StreamItem.cinemaVideoCodec(): String {
    val parsedCodec = clientResolve?.stream?.raw?.parsed?.codec
    val text = listOfNotNull(parsedCodec, behaviorHints.filename, clientResolve?.filename, name, title, description).joinToString(" ")
    return when {
        av1Pattern.containsMatchIn(text) -> "AV1"
        hevcPattern.containsMatchIn(text) -> "HEVC / H.265"
        avcPattern.containsMatchIn(text) -> "H.264 / AVC"
        else -> "Unknown"
    }
}

private val cachedTagPattern = Regex("(?i)\\[(RD|AD|PM|TB|DL|ED|OC|DLB)\\+\\]")

internal fun StreamItem.cinemaIsCached(): Boolean {
    debridCacheStatus?.let { cache ->
        if (cache.state == StreamDebridCacheState.CACHED) return true
        if (cache.state == StreamDebridCacheState.NOT_CACHED) return false
    }
    clientResolve?.isCached?.let { return it }
    if (badges.any { badge ->
            badge.name.contains("uncached", ignoreCase = true) ||
                badge.name.contains("not cached", ignoreCase = true)
        }
    ) {
        return false
    }
    if (badges.any { badge ->
            badge.name.contains("cached", ignoreCase = true) ||
                badge.name.contains("instant", ignoreCase = true)
        }
    ) {
        return true
    }
    val text = listOfNotNull(name, title, description).joinToString(" ")
    if (text.contains("uncached", ignoreCase = true) || text.contains("not cached", ignoreCase = true)) {
        return false
    }
    return text.contains("⚡") || cachedTagPattern.containsMatchIn(text)
}

private val textFileSizePattern = Regex("(?i)(?<![a-z0-9])(\\d+(?:\\.\\d+)?)\\s*(tib|tb|gib|gb|mib|mb)(?![a-z0-9])")

internal fun StreamItem.cinemaFileSizeBytes(): Long? {
    behaviorHints.videoSize?.takeIf { it > 0L }?.let { return it }
    clientResolve?.stream?.raw?.size?.takeIf { it > 0L }?.let { return it }
    val text = listOfNotNull(name, title, description).joinToString(" ")
    val match = textFileSizePattern.find(text) ?: return null
    val amount = match.groupValues[1].toDoubleOrNull()?.takeIf { it > 0.0 } ?: return null
    val multiplier = when (match.groupValues[2].lowercase()) {
        "tib", "tb" -> 1024.0 * 1024.0 * 1024.0 * 1024.0
        "gib", "gb" -> 1024.0 * 1024.0 * 1024.0
        "mib", "mb" -> 1024.0 * 1024.0
        else -> return null
    }
    return (amount * multiplier).toLong().takeIf { it > 0L }
}

private fun cinemaQualityRank(quality: String): Int = when (quality) {
    "2160p / 4K" -> 5
    "1440p" -> 4
    "1080p" -> 3
    "720p" -> 2
    "SD" -> 1
    else -> 0
}

internal fun sortCinemaStreams(streams: List<StreamItem>, sort: CinemaStreamSort): List<StreamItem> = when (sort) {
    CinemaStreamSort.DEFAULT -> streams
    CinemaStreamSort.QUALITY -> streams.sortedByDescending { cinemaQualityRank(it.cinemaQuality()) }
    CinemaStreamSort.SIZE_DESC -> streams.sortedWith(
        compareByDescending<StreamItem> { it.cinemaFileSizeBytes() != null }
            .thenByDescending { it.cinemaFileSizeBytes() ?: 0L },
    )
    CinemaStreamSort.SIZE_ASC -> streams.sortedWith(
        compareByDescending<StreamItem> { it.cinemaFileSizeBytes() != null }
            .thenBy { it.cinemaFileSizeBytes() ?: Long.MAX_VALUE },
    )
    CinemaStreamSort.CACHED_FIRST -> streams.sortedByDescending { if (it.cinemaIsCached()) 1 else 0 }
}

@Composable
internal fun CinemaStreamFilters(groups: List<AddonStreamGroup>, filter: CinemaStreamFilter, onChange: (CinemaStreamFilter) -> Unit) {
    val streams = remember(groups) { groups.flatMap { it.streams } }
    val qualityOrder = remember { listOf("2160p / 4K", "1440p", "1080p", "720p", "SD", "Unknown") }
    val hdrOrder = remember { listOf("Dolby Vision", "HDR10+", "HDR", "SDR") }
    val codecOrder = remember { listOf("AV1", "HEVC / H.265", "H.264 / AVC", "Unknown") }
    val qualities = remember(streams) { streams.map { it.cinemaQuality() }.distinct().sortedBy { qualityOrder.indexOf(it).let { idx -> if (idx < 0) Int.MAX_VALUE else idx } } }
    val languages = remember(streams) { streams.flatMap { it.cinemaAudioLanguages() }.distinct().sorted() }
    val hdrFormats = remember(streams) { streams.flatMap { it.cinemaHdrFormats() }.distinct().sortedBy { hdrOrder.indexOf(it).let { idx -> if (idx < 0) Int.MAX_VALUE else idx } } }
    val codecs = remember(streams) { streams.map { it.cinemaVideoCodec() }.distinct().sortedBy { codecOrder.indexOf(it).let { idx -> if (idx < 0) Int.MAX_VALUE else idx } } }
    val hasCached = remember(streams) { streams.any { it.cinemaIsCached() } }

    Column(Modifier.fillMaxWidth().padding(bottom = 12.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Text("Find your stream", style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.onSurface)
        FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
            FilterMenu("Quality", filter.quality, qualities) { onChange(filter.copy(quality = it)) }
            FilterMenu("Audio", filter.language, languages) { onChange(filter.copy(language = it)) }
            if (hdrFormats.size > 1 || filter.hdr != null) {
                FilterMenu("HDR", filter.hdr, hdrFormats) { onChange(filter.copy(hdr = it)) }
            }
            if (codecs.size > 1 || filter.codec != null) {
                FilterMenu("Codec", filter.codec, codecs) { onChange(filter.copy(codec = it)) }
            }
            SortMenu(filter.sort) { onChange(filter.copy(sort = it)) }
            if (hasCached || filter.cachedOnly) {
                FilterChip(
                    selected = filter.cachedOnly,
                    onClick = { onChange(filter.copy(cachedOnly = !filter.cachedOnly)) },
                    label = { Text("Cached only") },
                )
            }
            if (filter != CinemaStreamFilter()) {
                TextButton(onClick = { onChange(CinemaStreamFilter()) }) { Text("Reset filters") }
            }
        }
        val matchCount = remember(streams, filter) { streams.count(filter::matches) }
        Text("$matchCount of ${streams.size} streams • Preferences saved per profile. Unknown metadata stays selectable.", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

@Composable private fun SortMenu(selected: CinemaStreamSort, onSelect: (CinemaStreamSort) -> Unit) {
    var expanded by remember { mutableStateOf(false) }
    Box {
        OutlinedButton(onClick = { expanded = true }) { Text("Sort: ${selected.label}") }
        DropdownMenu(expanded, onDismissRequest = { expanded = false }) {
            CinemaStreamSort.entries.forEach { option ->
                DropdownMenuItem(text = { Text(option.label) }, onClick = { expanded = false; onSelect(option) })
            }
        }
    }
}

@Composable private fun FilterMenu(label: String, selected: String?, options: List<String>, onSelect: (String?) -> Unit) {
    var expanded by remember { mutableStateOf(false) }
    Box {
        OutlinedButton(onClick = { expanded = true }) { Text("$label: ${selected ?: "Any"}") }
        DropdownMenu(expanded, onDismissRequest = { expanded = false }) {
            DropdownMenuItem(text = { Text("Any") }, onClick = { expanded = false; onSelect(null) })
            options.forEach { option -> DropdownMenuItem(text = { Text(option) }, onClick = { expanded = false; onSelect(option) }) }
        }
    }
}
