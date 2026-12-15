package com.nuvio.app.features.tracking

import kotlinx.coroutines.*
import kotlinx.serialization.encodeToString
import kotlinx.serialization.decodeFromString
import kotlinx.serialization.json.Json
import kotlin.test.*

class PlaybackOutboxEngineTest {
    private fun event(episode: Int = 1, progress: Double = 90.0) = TrackingScrobbleEvent(
        TrackingMediaReference(TrackingMediaKind.SHOW, ids = TrackingExternalIds(imdb = "tt1234567"), episode = TrackingEpisode(1, episode), catalog = TrackingCatalogReference("anime-addon:title", "anime", "tt1234567:1:$episode")), progress)
    @Test fun offlineStopSurvivesRestartAndIsAcknowledgedOnlyAfterSuccess() = runBlocking {
        var disk = ""; var offline = true; var calls = 0
        fun engine(initial: PlaybackQueueState) = PlaybackOutboxEngine(initial,
            { disk = Json.encodeToString(it) }, { 1 }, { "account-a" }, { 1000 }) {
            assertTrue(disk.contains("tt1234567")); assertTrue(disk.contains("anime-addon:title")); calls++; if(offline) throw Exception("offline")
        }
        val first = engine(PlaybackQueueState())
        assertFailsWith<Exception> { first.submit(1, "trakt", TrackingScrobbleAction.STOP, event()) {} }
        assertEquals(1, first.state.value.pending.size)
        val restarted = engine(Json.decodeFromString<PlaybackQueueState>(disk))
        offline = false; restarted.retry(force = true)
        assertEquals(2, calls); assertTrue(restarted.state.value.pending.isEmpty())
        assertEquals(1000, restarted.state.value.lastDelivered.values.single())
    }
    @Test fun queueCannotCrossProfilesOrProviderAccounts() = runBlocking {
        var profile = 1; var account = "a"; var delivered = 0
        val item = QueuedPlayback("one", 1, "simkl", "a", event(), 0)
        val engine = PlaybackOutboxEngine(PlaybackQueueState(listOf(item)), {}, { profile }, { account }) { delivered++ }
        profile = 2; engine.retry(true); assertEquals(0, delivered)
        profile = 1; account = "b"; engine.retry(true); assertEquals(0, delivered)
        account = "a"; engine.retry(true); assertEquals(1, delivered)
    }
    @Test fun newerProgressSupersedesOnlyTheSameEpisode() = runBlocking {
        val engine = PlaybackOutboxEngine(PlaybackQueueState(), {}, {1}, {"a"}) { throw Exception("offline") }
        suspend fun stop(e: Int, p: Double) { try { engine.submit(1,"trakt",TrackingScrobbleAction.STOP,event(e,p)) {} } catch(_: Exception) {} }
        stop(1, 40.0); stop(2, 60.0); stop(1, 80.0)
        assertEquals(2, engine.state.value.pending.size)
        assertEquals(80.0, engine.state.value.pending.single { it.event.media.episode?.number == 1 }.event.progressPercent)
        var live = false
        engine.submit(1,"trakt",TrackingScrobbleAction.START,event(1)) { live = true }
        assertTrue(live); assertEquals(2, engine.state.value.pending.single().event.media.episode?.number)
    }
    @Test fun permanentFailureNeedsManualRetryWhileOfflineUsesBackoff() = runBlocking {
        var clock = 1000L; var calls = 0
        val item = QueuedPlayback("one",1,"trakt","a",event(),0)
        val engine = PlaybackOutboxEngine(PlaybackQueueState(listOf(item)), {}, {1}, {"a"}, {clock}) { calls++; throw TrackingDeliveryException(400) }
        engine.retry(); clock += 1_000_000; engine.retry(); assertEquals(1,calls)
        engine.retry(true); assertEquals(2,calls)
        assertFalse(playbackFailureIsRetryable(TrackingDeliveryException(401)))
        assertTrue(playbackFailureIsRetryable(TrackingDeliveryException(503)))
        assertTrue(playbackFailureIsRetryable(com.nuvio.app.features.simkl.SimklApiException(503, "token_refresh_transient", "retry")))
        assertEquals(15000, playbackRetryDelay(0)); assertEquals(900000, playbackRetryDelay(99))
    }

    @Test fun simklTransientRefreshFailureRemainsRetryableWithoutBlocking() = runBlocking {
        val item = QueuedPlayback("one", 1, "simkl", "a", event(), 0)
        val engine = PlaybackOutboxEngine(PlaybackQueueState(listOf(item)), {}, { 1 }, { "a" }, { 1000L }) {
            throw com.nuvio.app.features.simkl.SimklApiException(503, "token_refresh_transient", "offline")
        }
        engine.retry(force = true)
        val updated = engine.state.value.pending.single()
        assertFalse(updated.blocked)
        assertEquals(1, updated.attempts)
    }
    @Test fun storageFailurePreventsNetworkDelivery() = runBlocking {
        var sent = false
        val engine = PlaybackOutboxEngine(PlaybackQueueState(), { throw Exception("disk full") }, {1}, {"a"}) { sent=true }
        assertFailsWith<Exception> { engine.submit(1,"trakt",TrackingScrobbleAction.STOP,event()) {} }
        assertFalse(sent); assertTrue(engine.state.value.pending.isEmpty())
    }
    @Test fun cancellationPreservesWriteAheadEntry() = runBlocking {
        val engine = PlaybackOutboxEngine(PlaybackQueueState(), {}, {1}, {"a"}) { throw CancellationException() }
        assertFailsWith<CancellationException> { engine.submit(1,"trakt",TrackingScrobbleAction.STOP,event()) {} }
        assertEquals(1,engine.state.value.pending.size)
    }
    @Test fun transientFailureWaitsUntilBackoffIsDue() = runBlocking {
        var clock = 1000L; var calls = 0; var offline = true
        val item = QueuedPlayback("one",1,"trakt","a",event(),0)
        val engine = PlaybackOutboxEngine(PlaybackQueueState(listOf(item)), {}, {1}, {"a"}, {clock}) { calls++; if(offline) throw Exception("offline") }
        engine.retry(); engine.retry(); assertEquals(1,calls)
        clock += 15000; offline=false; engine.retry(); assertEquals(2,calls)
        assertTrue(engine.state.value.pending.isEmpty())
    }
    @Test fun olderAcknowledgementCannotRemoveNewerPendingProgress() = runBlocking {
        val started = CompletableDeferred<Unit>(); val release = CompletableDeferred<Unit>()
        val engine = PlaybackOutboxEngine(PlaybackQueueState(), {}, {1}, {"a"}) {
            if(it.event.progressPercent == 40.0) { started.complete(Unit); release.await() } else throw Exception("offline")
        }
        val old = launch { engine.submit(1,"trakt",TrackingScrobbleAction.STOP,event(progress=40.0)) {} }
        started.await()
        assertFailsWith<Exception> { engine.submit(1,"trakt",TrackingScrobbleAction.STOP,event(progress=80.0)) {} }
        release.complete(Unit); old.join()
        assertEquals(80.0, engine.state.value.pending.single().event.progressPercent)
    }
    @Test fun discardingOneProfileKeepsOtherProfilesAndAcknowledgementHistory() = runBlocking {
        val one=QueuedPlayback("one",1,"trakt","a",event(),0)
        val engine=PlaybackOutboxEngine(PlaybackQueueState(listOf(one,one.copy(id="two",profileId=2)),mapOf("1:trakt:a" to 1000L)), {}, {1}, {"a"}) {}
        engine.discardPending(1)
        assertEquals(2,engine.state.value.pending.single().profileId)
        assertEquals(1000L,engine.state.value.lastDelivered["1:trakt:a"])
    }
    @Test fun accountChangeDuringDeliveryDoesNotAcknowledgeWrongSession() = runBlocking {
        var account = "a"
        val engine = PlaybackOutboxEngine(PlaybackQueueState(), {}, {1}, {account}) { account="b" }
        engine.submit(1,"trakt",TrackingScrobbleAction.STOP,event()) {}
        assertEquals(1,engine.state.value.pending.size)
        assertTrue(engine.state.value.lastDelivered.isEmpty())
    }
    @Test fun retrySkipsItemCurrentlyInFlightInsideSubmit() = runBlocking {
        val started = CompletableDeferred<Unit>()
        val release = CompletableDeferred<Unit>()
        var deliveries = 0
        val engine = PlaybackOutboxEngine(PlaybackQueueState(), {}, { 1 }, { "a" }) {
            deliveries++
            started.complete(Unit)
            release.await()
        }
        val job = launch { engine.submit(1, "trakt", TrackingScrobbleAction.STOP, event()) {} }
        started.await()
        engine.retry(force = true)
        assertEquals(1, deliveries)
        release.complete(Unit)
        job.join()
        assertEquals(1, deliveries)
        assertTrue(engine.state.value.pending.isEmpty())
    }
}
