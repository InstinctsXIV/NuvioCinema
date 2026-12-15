package com.nuvio.app.features.tracking

import com.nuvio.app.core.storage.DesktopStorage
import java.awt.Desktop
import java.net.InetAddress
import java.net.ServerSocket
import java.net.URI
import java.nio.file.Files
import java.nio.file.Path
import java.util.Properties
import java.util.concurrent.ConcurrentHashMap

private val configurationPath: Path by lazy {
    System.getenv("NUVIO_TRACKING_CONFIG")?.takeIf(String::isNotBlank)?.let { Path.of(it).toAbsolutePath().normalize() }
        ?: DesktopStorage.rootDir.resolve("tracking-clients.properties")
}
private val clientProperties by lazy {
    Properties().apply {
        if (Files.isRegularFile(configurationPath)) runCatching {
            Files.newInputStream(configurationPath).use { load(it) }
        }
    }
}
internal actual fun trackingClientSetting(name: String, fallback: String): String =
    clientProperties.getProperty(name)?.trim()?.takeIf(String::isNotBlank) ?: fallback
internal actual fun trackingSetupFilePath(): String? = configurationPath.toString()
internal actual fun openTrackingSetupFolder() {
    Files.createDirectories(configurationPath.parent)
    if (!Files.exists(configurationPath)) Files.writeString(configurationPath, """
        # Public client IDs for YOUR registered applications. No passwords or client secrets.
        # Restart Nuvio Cinema after editing. See TRACKING-SETUP.md in the release folder.
        TRAKT_CLIENT_ID=
        # Copy the registered redirect URI from your Trakt application settings.
        TRAKT_REDIRECT_URI=
        SIMKL_CLIENT_ID=
        SIMKL_REDIRECT_URI=http://127.0.0.1:47623/oauth/simkl
        SIMKL_AUTH_VERSION=2
    """.trimIndent() + "\n")
    runCatching {
        if (Desktop.isDesktopSupported()) {
            val desktop = Desktop.getDesktop()
            if (desktop.isSupported(Desktop.Action.OPEN)) {
                desktop.open(configurationPath.parent.toFile())
            }
        }
    }
}

/** Accept callbacks on loopback only; repositories verify the unpredictable OAuth state. */
internal actual object TrackingBrowserCallback {
    private val listeners = ConcurrentHashMap<String, ServerSocket>()

    actual fun listen(redirectUri: String, onCallback: (String) -> Unit): Boolean = runCatching {
        val uri = URI(redirectUri)
        require(uri.scheme == "http" && uri.host == "127.0.0.1" && uri.port in 1..65535)
        require(uri.rawQuery == null && uri.rawFragment == null && uri.userInfo == null)
        cancel(redirectUri)
        val server = ServerSocket(uri.port, 2, InetAddress.getByName("127.0.0.1"))
        server.soTimeout = 300_000
        listeners[redirectUri] = server
        Thread({
            try {
                val deadline = System.nanoTime() + 300_000_000_000L
                while (!server.isClosed && System.nanoTime() < deadline) {
                    server.soTimeout = ((deadline - System.nanoTime()) / 1_000_000L).coerceIn(1, 300_000).toInt()
                    var callback: String? = null
                    val socket = try {
                        server.accept()
                    } catch (_: java.net.SocketTimeoutException) {
                        break
                    }
                    try {
                        socket.use { client ->
                            client.soTimeout = 3_000
                            val reader = client.getInputStream().bufferedReader()
                            val line = buildString {
                                repeat(8192) {
                                    val next = reader.read()
                                    if (next < 0 || next == '\n'.code) return@buildString
                                    if (next != '\r'.code) append(next.toChar())
                                }
                            }
                            val parts = line.split(' ')
                            val request = parts.getOrNull(1)?.let { runCatching { URI(it) }.getOrNull() }
                            val requestPath = request?.rawPath.orEmpty().ifEmpty { "/" }
                            val expectedPath = uri.rawPath.orEmpty().ifEmpty { "/" }
                            val accepted = parts.firstOrNull() == "GET" && requestPath == expectedPath &&
                                request?.rawQuery != null && request.host == null
                            if (accepted) callback = redirectUri + "?" + request!!.rawQuery
                            val body = if (accepted) "Return to Nuvio Cinema to see whether authorization succeeded. You can close this tab." else "Not found."
                            val bytes = body.toByteArray(Charsets.UTF_8)
                            client.getOutputStream().write(("HTTP/1.1 ${if (accepted) "200 OK" else "404 Not Found"}\r\n" +
                                "Content-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\n" +
                                "Content-Length: ${bytes.size}\r\nConnection: close\r\n\r\n").toByteArray() + bytes)
                        }
                    } catch (_: Exception) {
                        // Ignore speculative browser preconnect timeouts or malformed local sockets.
                    }
                    if (callback != null) { onCallback(callback!!); break }
                }
            } catch (_: Exception) {
                // Cancellation, timeout or invalid local request. Never log callback codes.
            } finally {
                listeners.remove(redirectUri, server)
                runCatching { server.close() }
            }
        }, "Cinema OAuth callback").apply { isDaemon = true; start() }
        true
    }.getOrDefault(false)

    actual fun cancel(redirectUri: String) {
        listeners.remove(redirectUri)?.let { runCatching { it.close() } }
    }
}

