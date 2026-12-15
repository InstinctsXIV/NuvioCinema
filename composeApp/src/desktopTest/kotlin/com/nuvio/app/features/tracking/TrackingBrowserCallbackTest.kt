package com.nuvio.app.features.tracking

import java.net.ServerSocket
import java.net.Socket
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import kotlin.test.*

class TrackingBrowserCallbackTest {
    @Test fun refusesNonLoopbackRedirects() {
        assertFalse(TrackingBrowserCallback.listen("http://0.0.0.0:47623/oauth/test") {})
        assertFalse(TrackingBrowserCallback.listen("https://example.com/callback") {})
    }

    @Test fun wrongPathDoesNotConsumeListenerAndCallbackIsDeliveredOnce() {
        val port = ServerSocket(0).use { it.localPort }
        val redirect = "http://127.0.0.1:$port/oauth/test"
        val callbacks = LinkedBlockingQueue<String>()
        assertTrue(TrackingBrowserCallback.listen(redirect) { callbacks.offer(it) })
        try {
            fun request(path: String): String = Socket("127.0.0.1", port).use { socket ->
                socket.soTimeout = 2000
                socket.getOutputStream().write("GET $path HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n".toByteArray())
                socket.getInputStream().bufferedReader().readText()
            }
            assertTrue(request("/favicon.ico").startsWith("HTTP/1.1 404"))
            assertTrue(callbacks.isEmpty())
            assertTrue(request("/oauth/test?code=test-code&state=test-state").startsWith("HTTP/1.1 200"))
            assertEquals("$redirect?code=test-code&state=test-state", callbacks.poll(2, TimeUnit.SECONDS))
            assertTrue(callbacks.isEmpty())
        } finally { TrackingBrowserCallback.cancel(redirect) }
    }

    @Test fun abortedPreconnectDoesNotKillLoopbackListener() {
        val port = ServerSocket(0).use { it.localPort }
        val redirect = "http://127.0.0.1:$port/oauth/test"
        val callbacks = LinkedBlockingQueue<String>()
        assertTrue(TrackingBrowserCallback.listen(redirect) { callbacks.offer(it) })
        try {
            // Simulate a browser preconnect socket that closes immediately without sending HTTP bytes.
            Socket("127.0.0.1", port).use { }
            val response = Socket("127.0.0.1", port).use { socket ->
                socket.soTimeout = 2000
                socket.getOutputStream().write("GET /oauth/test?code=abc&state=xyz HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n".toByteArray())
                socket.getInputStream().bufferedReader().readText()
            }
            assertTrue(response.startsWith("HTTP/1.1 200"))
            assertEquals("$redirect?code=abc&state=xyz", callbacks.poll(2, TimeUnit.SECONDS))
        } finally { TrackingBrowserCallback.cancel(redirect) }
    }
}
