package com.nuvio.app.features.plugins.runtime

import com.dokar.quickjs.QuickJs
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.asCoroutineDispatcher
import java.util.concurrent.Executors

// Keep native scraper work off the shared pool used by browsing and artwork.
internal val pluginDispatcher: CoroutineDispatcher =
    Executors.newFixedThreadPool(4) { runnable ->
        Thread(runnable, "cinema-plugin-worker").apply { isDaemon = true }
    }.asCoroutineDispatcher()

internal fun QuickJs.configurePluginRuntime() {
    evaluationTimeoutMillis = PLUGIN_TIMEOUT_MS
}

// A fixed pool can migrate a suspended runtime between OS threads. Four
// single-thread lanes preserve affinity while independent scrapers run in parallel.
private val runtimeLaneIndex = java.util.concurrent.atomic.AtomicInteger()
private val runtimeLanes = Array(4) { index ->
    Executors.newSingleThreadExecutor { runnable ->
        Thread(runnable, "cinema-js-lane-$index").apply { isDaemon = true }
    }.asCoroutineDispatcher()
}
internal fun pluginRuntimeDispatcher(): CoroutineDispatcher {
    com.nuvio.app.features.plugins.configureDesktopQuickJsLibrary()
    return runtimeLanes[Math.floorMod(runtimeLaneIndex.getAndIncrement(), runtimeLanes.size)]
}
