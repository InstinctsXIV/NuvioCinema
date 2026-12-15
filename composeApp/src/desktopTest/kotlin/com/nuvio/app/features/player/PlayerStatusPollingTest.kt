package com.nuvio.app.features.player
import kotlinx.coroutines.*
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlin.test.*

@OptIn(DelicateCoroutinesApi::class, ExperimentalCoroutinesApi::class)
class PlayerStatusPollingTest {
    @Test fun stalledNativeReadDoesNotBlockUiOrPublishAfterCancellation() {
        newSingleThreadContext("test-ui").use { ui -> runBlocking(ui) {
            val started = CountDownLatch(1)
            val release = CountDownLatch(1)
            var published = false
            val reader = launch {
                readPlayerStatusOffUi { started.countDown(); release.await(5,TimeUnit.SECONDS) }
                published = true
            }
            try {
                assertTrue(withContext(Dispatchers.IO) { started.await(5,TimeUnit.SECONDS) })
                assertEquals(42, withTimeout(1000) { async { 42 }.await() })
                reader.cancel()
            } finally { release.countDown() }
            reader.join()
            assertFalse(published)
        } }
    }
}
