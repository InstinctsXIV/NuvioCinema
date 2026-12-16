package com.nuvio.app.features.plugins

import com.nuvio.app.core.storage.DesktopCache
import java.util.Locale

private const val QuickJsLibraryPathProperty = "com.dokar.quickjs.library.path"
private const val QuickJsLibraryNameProperty = "com.dokar.quickjs.library.name"

@Volatile
private var quickJsLibraryConfigured = false

internal fun configureDesktopQuickJsLibrary() {
    if (quickJsLibraryConfigured) return
    synchronized(DesktopQuickJsLibrary) {
        if (quickJsLibraryConfigured) return
        if (!System.getProperty(QuickJsLibraryPathProperty).isNullOrBlank()) {
            quickJsLibraryConfigured = true
            return
        }
        val osName = System.getProperty("os.name").orEmpty().lowercase(Locale.ROOT)
        val osPrefix = when {
            osName.contains("linux") -> "linux"
            osName.contains("mac") || osName.contains("osx") -> "macos"
            osName.contains("windows") -> "windows"
            else -> return
        }
        val osArch = System.getProperty("os.arch").orEmpty().lowercase(Locale.ROOT)
        val archSuffix = when (osArch) {
            "aarch64", "arm64" -> "aarch64"
            "amd64", "x86_64", "x64" -> "x64"
            else -> return
        }
        val extension = when (osPrefix) {
            "linux" -> "so"
            "macos" -> "dylib"
            else -> "dll"
        }
        val libraryName = "libquickjs.$extension"
        val resourceFolder = "${osPrefix}_$archSuffix"
        val resource = "jni/$resourceFolder/$libraryName"
        val resourceUrl = requireNotNull(
            DesktopQuickJsLibrary::class.java.classLoader?.getResource(resource),
        ) { "Missing QuickJS native library resource: $resource" }
        val directory = DesktopCache.installVersionedResources(
            namespace = "quickjs/$resourceFolder",
            resources = mapOf(libraryName to resourceUrl),
        )
        System.setProperty(QuickJsLibraryPathProperty, directory.toAbsolutePath().toString())
        System.setProperty(QuickJsLibraryNameProperty, libraryName)
        quickJsLibraryConfigured = true
    }
}

private object DesktopQuickJsLibrary
