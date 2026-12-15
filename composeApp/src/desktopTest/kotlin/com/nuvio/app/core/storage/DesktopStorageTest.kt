package com.nuvio.app.core.storage

import java.nio.file.Files
import java.nio.file.attribute.FileTime
import java.util.Comparator
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNotEquals
import kotlin.test.assertNull
import kotlin.test.assertSame
import kotlin.test.assertTrue

class DesktopStorageTest {
    @Test
    fun unchanged_operations_do_not_rewrite_the_store() {
        val directory = Files.createTempDirectory("desktop-storage-test")
        val file = directory.resolve("preferences.properties")
        try {
            val store = DesktopStorage.Store(file)
            store.putString("key", "value")
            val sentinel = FileTime.fromMillis(1_000L)
            Files.setLastModifiedTime(file, sentinel)

            store.putString("key", "value")
            store.remove("missing")
            store.removeAll(listOf("also-missing"))

            assertEquals(sentinel, Files.getLastModifiedTime(file))

            store.putString("key", "updated")

            assertNotEquals(sentinel, Files.getLastModifiedTime(file))
        } finally {
            Files.deleteIfExists(file)
            Files.deleteIfExists(directory)
        }
    }

    @Test
    fun putAll_batches_changes_and_skips_noop() {
        val directory = Files.createTempDirectory("desktop-storage-putall-test")
        val file = directory.resolve("preferences.properties")
        try {
            val store = DesktopStorage.Store(file)
            store.putAll(mapOf("a" to "1", "b" to "2"))
            assertEquals("1", store.getString("a"))
            assertEquals("2", store.getString("b"))

            val sentinel = FileTime.fromMillis(1_000L)
            Files.setLastModifiedTime(file, sentinel)
            store.putAll(mapOf("a" to "1", "b" to "2"))
            assertEquals(sentinel, Files.getLastModifiedTime(file))
        } finally {
            Files.deleteIfExists(file)
            Files.deleteIfExists(directory)
        }
    }

    @Test
    fun wipeDirectory_preserves_tracking_and_window_stores_in_place() {
        val directory = Files.createTempDirectory("desktop-storage-wipe-test")
        try {
            val accountFile = directory.resolve("nuvio_trakt_settings.properties")
            val trackingFile = directory.resolve("tracking-clients.properties")
            val windowFile = directory.resolve("nuvio_window_state.properties")
            val accountStore = DesktopStorage.Store(accountFile)
            val trackingStore = DesktopStorage.Store(trackingFile)
            val windowStore = DesktopStorage.Store(windowFile)
            accountStore.putString("token", "secret")
            trackingStore.putString("TRAKT_CLIENT_ID", "client-123")
            windowStore.putString("window_width", "1280")

            val storeMap = mapOf(
                "nuvio_trakt_settings" to accountStore,
                "tracking-clients" to trackingStore,
                "nuvio_window_state" to windowStore,
            )
            DesktopStorage.wipeDirectory(directory, storeMap)

            assertFalse(Files.exists(accountFile))
            assertNull(accountStore.getString("token"))
            assertTrue(Files.exists(trackingFile))
            assertTrue(Files.exists(windowFile))
            assertEquals("client-123", trackingStore.getString("TRAKT_CLIENT_ID"))
            assertEquals("1280", windowStore.getString("window_width"))
            assertSame(accountStore, storeMap["nuvio_trakt_settings"])
        } finally {
            Files.walk(directory).use { stream ->
                stream.sorted(Comparator.reverseOrder()).forEach { Files.deleteIfExists(it) }
            }
        }
    }

    @Test
    fun load_failure_preserves_existing_file_without_overwriting() {
        val directory = Files.createTempDirectory("desktop-storage-loadfail-test")
        val file = directory.resolve("corrupted.properties")
        val rawContent = "broken=\\uZZZZ\nkeep=true\n"
        try {
            Files.writeString(file, rawContent)
            val store = DesktopStorage.Store(file)
            assertNull(store.getString("keep"))
            store.putString("newKey", "newValue")
            store.putAll(mapOf("anotherKey" to "anotherValue"))
            store.remove("keep")
            assertEquals(rawContent, Files.readString(file))
        } finally {
            Files.walk(directory).use { stream ->
                stream.sorted(Comparator.reverseOrder()).forEach { Files.deleteIfExists(it) }
            }
        }
    }
}
