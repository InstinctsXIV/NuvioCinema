package com.nuvio.app.core.storage

import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.Paths
import java.nio.file.StandardCopyOption
import java.util.Comparator
import java.util.Locale
import java.util.Properties
import kotlin.io.path.exists

internal object DesktopStorage {
    private val json = Json { ignoreUnknownKeys = true }
    private val stores = mutableMapOf<String, Store>()
    private val preservedFilesOnWipe = setOf(
        "tracking-clients.properties",
        "nuvio_window_state.properties",
        "nuvio_desktop_renderer.properties",
        "nuvio_app_icon.properties",
    )

    val rootDir: Path by lazy {
        resolveAppDataDir().also { Files.createDirectories(it) }
    }

    val cacheDir: Path by lazy {
        resolveCacheDir().also { Files.createDirectories(it) }
    }

    fun store(name: String): Store = synchronized(stores) {
        stores.getOrPut(name) { Store(rootDir.resolve("$name.properties")) }
    }

    fun wipe() {
        synchronized(stores) {
            wipeDirectory(rootDir, stores)
        }
    }

    internal fun wipeDirectory(directory: Path, storeMap: Map<String, Store>) {
        if (directory.exists()) {
            Files.walk(directory).use { stream ->
                stream
                    .sorted(Comparator.reverseOrder())
                    .filter { path ->
                        path != directory && path.fileName?.toString() !in preservedFilesOnWipe
                    }
                    .forEach { path -> runCatching { Files.deleteIfExists(path) } }
            }
        }
        storeMap.values.forEach { store ->
            if (store.fileName !in preservedFilesOnWipe) {
                store.clearInMemory()
            }
        }
    }

    private fun resolveAppDataDir(): Path {
        val osName = System.getProperty("os.name").orEmpty().lowercase(Locale.ROOT)
        val userHome = Paths.get(System.getProperty("user.home").orEmpty())
        return when {
            osName.contains("mac") -> userHome.resolve("Library/Application Support/NuvioCinema")
            osName.contains("win") -> {
                val appData = System.getenv("APPDATA")?.takeIf { it.isNotBlank() }
                (appData?.let(Paths::get) ?: userHome.resolve("AppData/Roaming")).resolve("NuvioCinema")
            }
            else -> {
                val xdgConfig = System.getenv("XDG_CONFIG_HOME")?.takeIf { it.isNotBlank() }
                (xdgConfig?.let(Paths::get) ?: userHome.resolve(".config")).resolve("nuvio-cinema")
            }
        }
    }

    private fun resolveCacheDir(): Path {
        val osName = System.getProperty("os.name").orEmpty().lowercase(Locale.ROOT)
        val userHome = Paths.get(System.getProperty("user.home").orEmpty())
        return when {
            osName.contains("mac") -> userHome.resolve("Library/Caches/NuvioCinema")
            osName.contains("win") -> {
                val localAppData = System.getenv("LOCALAPPDATA")?.takeIf { it.isNotBlank() }
                (localAppData?.let(Paths::get) ?: userHome.resolve("AppData/Local")).resolve("NuvioCinema/Cache")
            }
            else -> {
                val xdgCache = System.getenv("XDG_CACHE_HOME")?.takeIf { it.isNotBlank() }
                (xdgCache?.let(Paths::get) ?: userHome.resolve(".cache")).resolve("nuvio-cinema")
            }
        }
    }

    internal class Store(
        private val file: Path,
    ) {
        internal val fileName: String get() = file.fileName?.toString().orEmpty()
        private val lock = Any()
        private val properties = Properties()
        private var loaded = false
        private var loadFailed = false

        fun contains(key: String): Boolean = synchronized(lock) {
            ensureLoaded()
            properties.containsKey(key)
        }

        fun getString(key: String): String? = synchronized(lock) {
            ensureLoaded()
            properties.getProperty(key)
        }

        fun putString(key: String, value: String?) = synchronized(lock) {
            ensureLoaded()
            if (loadFailed) return@synchronized
            val changed = if (value == null) {
                properties.remove(key) != null
            } else {
                properties.setProperty(key, value) != value
            }
            if (changed) persist()
        }

        fun putAll(entries: Map<String, String?>) = synchronized(lock) {
            ensureLoaded()
            if (loadFailed) return@synchronized
            var changed = false
            entries.forEach { (key, value) ->
                val updated = if (value == null) {
                    properties.remove(key) != null
                } else {
                    properties.setProperty(key, value) != value
                }
                if (updated) changed = true
            }
            if (changed) persist()
        }

        fun getBoolean(key: String): Boolean? =
            getString(key)?.toBooleanStrictOrNull()

        fun putBoolean(key: String, value: Boolean) {
            putString(key, value.toString())
        }

        fun getInt(key: String): Int? =
            getString(key)?.toIntOrNull()

        fun putInt(key: String, value: Int) {
            putString(key, value.toString())
        }

        fun getFloat(key: String): Float? =
            getString(key)?.toFloatOrNull()

        fun putFloat(key: String, value: Float) {
            putString(key, value.toString())
        }

        fun getStringSet(key: String): Set<String>? =
            getString(key)?.let { payload ->
                runCatching { json.decodeFromString<List<String>>(payload).toSet() }.getOrNull()
            }

        fun putStringSet(key: String, values: Set<String>) {
            putString(key, json.encodeToString(values.toList()))
        }

        fun remove(key: String) = synchronized(lock) {
            ensureLoaded()
            if (loadFailed) return@synchronized
            if (properties.remove(key) != null) persist()
        }

        fun removeAll(keys: Iterable<String>) = synchronized(lock) {
            ensureLoaded()
            if (loadFailed) return@synchronized
            var changed = false
            keys.forEach { key ->
                if (properties.remove(key) != null) changed = true
            }
            if (changed) persist()
        }

        fun clearInMemory() = synchronized(lock) {
            properties.clear()
            loaded = false
            loadFailed = false
        }

        private fun ensureLoaded() {
            if (loaded) return
            properties.clear()
            if (!file.exists()) {
                loaded = true
                loadFailed = false
                return
            }
            try {
                Files.newInputStream(file).use { input ->
                    properties.load(input)
                }
                loaded = true
                loadFailed = false
            } catch (_: Throwable) {
                properties.clear()
                loaded = false
                loadFailed = true
            }
        }

        private fun persist() {
            if (loadFailed) return
            Files.createDirectories(file.parent)
            val pending = Files.createTempFile(file.parent, file.fileName.toString(), ".part")
            try {
                Files.newOutputStream(pending).use { output ->
                    properties.store(output, "Nuvio desktop preferences")
                }
                runCatching {
                    Files.move(
                        pending,
                        file,
                        StandardCopyOption.ATOMIC_MOVE,
                        StandardCopyOption.REPLACE_EXISTING,
                    )
                }.getOrElse {
                    Files.move(pending, file, StandardCopyOption.REPLACE_EXISTING)
                }
            } finally {
                Files.deleteIfExists(pending)
            }
        }
    }
}
