package com.nuvio.app.features.plugins.runtime.js

import com.dokar.quickjs.QuickJs
import kotlinx.atomicfu.locks.SynchronizedObject
import kotlinx.atomicfu.locks.synchronized
import com.nuvio.app.features.plugins.runtime.configurePluginRuntime
import kotlin.concurrent.Volatile

// quickjs-kt 1.0.15 uses an unsynchronized process-global JNI instance count.
// Concurrent create/close can clear its JavaVM cache while another runtime lives.
// Only lifecycle operations are serialized; evaluations and network jobs overlap.
private val runtimeLifecycleLock = SynchronizedObject()

internal class JsRuntime {
    suspend fun <T> use(block: suspend QuickJs.() -> T): T {
        // Keep a native runtime and all its promise callbacks on one worker.
        val dispatcher = com.nuvio.app.features.plugins.runtime.pluginRuntimeDispatcher()
        return kotlinx.coroutines.withContext(dispatcher) {
            val runtime = synchronized(runtimeLifecycleLock) { QuickJs.create(dispatcher) }
            try {
                runtime.configurePluginRuntime()
                runtime.block()
            } finally {
                synchronized(runtimeLifecycleLock) { runtime.close() }
            }
        }
    }

    companion object {
        @Volatile
        private var cachedPolyfillBytecode: ByteArray? = null

        @Volatile
        private var cachedCallBytecode: ByteArray? = null

        @Volatile
        private var cachedSettingsCallBytecode: ByteArray? = null

        fun polyfillBytecode(runtime: QuickJs): ByteArray =
            cachedPolyfillBytecode ?: runtime.compile(JsBindings.staticPolyfillCode, "polyfill.js", false).also {
                cachedPolyfillBytecode = it
            }

        fun callBytecode(runtime: QuickJs): ByteArray =
            cachedCallBytecode ?: runtime.compile(JsBindings.staticCallCode, "call.js", false).also {
                cachedCallBytecode = it
            }

        fun settingsCallBytecode(runtime: QuickJs): ByteArray =
            cachedSettingsCallBytecode
                ?: runtime.compile(JsBindings.staticSettingsCallCode, "settings-call.js", false).also {
                    cachedSettingsCallBytecode = it
                }
    }
}
