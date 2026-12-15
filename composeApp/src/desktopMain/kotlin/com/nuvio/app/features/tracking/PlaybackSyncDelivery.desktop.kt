package com.nuvio.app.features.tracking

import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.nuvio.app.core.storage.DesktopStorage
import com.nuvio.app.features.profiles.ProfileRepository
import com.nuvio.app.features.trakt.TraktAuthRepository
import com.nuvio.app.features.trakt.TraktConfig
import com.nuvio.app.features.simkl.SimklAuthRepository
import com.nuvio.app.features.simkl.SimklConfig
import com.nuvio.app.features.simkl.SimklApiException
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.*
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import kotlinx.serialization.encodeToString
import kotlinx.serialization.decodeFromString
import java.util.UUID
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter

@Serializable internal data class QueuedPlayback(
    val id: String, val profileId: Int, val provider: String, val account: String,
    val event: TrackingScrobbleEvent, val createdAt: Long,
    val attempts: Int = 0, val nextAttempt: Long = 0, val blocked: Boolean = false,
) {
    val key: String get() = "$profileId:$provider:$account:${event.media.stableKey}:${event.media.episode?.season}:${event.media.episode?.number}"
}
@Serializable internal data class PlaybackQueueState(
    val pending: List<QueuedPlayback> = emptyList(),
    val lastDelivered: Map<String, Long> = emptyMap(),
)
internal fun playbackRetryDelay(attempts: Int): Long = (15_000L * (1L shl attempts.coerceIn(0, 6))).coerceAtMost(900_000L)
internal fun playbackFailureIsRetryable(error: Throwable): Boolean {
    val status = when(error) { is TrackingDeliveryException -> error.status; is SimklApiException -> error.status; else -> null }
    return status == null || status == 408 || status == 429 || status >= 500
}

/** Durable latest-stop outbox. Network I/O never holds the persistence mutex. */
internal class PlaybackOutboxEngine(
    initial: PlaybackQueueState,
    private val save: (PlaybackQueueState) -> Unit,
    private val profile: () -> Int,
    private val account: (String) -> String?,
    private val now: () -> Long = System::currentTimeMillis,
    private val deliver: suspend (QueuedPlayback) -> Unit,
) {
    private val mutex = Mutex()
    private val drainMutex = Mutex()
    private val inFlightIds = mutableSetOf<String>()
    val isRetrying = MutableStateFlow(false)
    val state = MutableStateFlow(initial)
    private suspend fun change(transform: (PlaybackQueueState) -> PlaybackQueueState) = mutex.withLock {
        val updated = transform(state.value)
        if (updated == state.value) return@withLock
        save(updated) // Publish only after persistence succeeds.
        state.value = updated
    }
    suspend fun submit(profileId: Int, provider: String, action: TrackingScrobbleAction, event: TrackingScrobbleEvent, live: suspend () -> Unit) {
        val owner = account(provider) ?: throw TrackingDeliveryException(401)
        if (profileId != profile()) throw TrackingDeliveryException(401)
        val item = QueuedPlayback(UUID.randomUUID().toString(), profileId, provider, owner,
            event.copy(media = event.media.copy(posterUrl = null)), now())
        if (action != TrackingScrobbleAction.STOP) {
            // A newer playback session supersedes stale queued stop/progress for this exact episode.
            change { it.copy(pending = it.pending.filterNot { old -> old.key == item.key }) }
            live()
            return
        }
        require(event.progressPercent.isFinite() && event.progressPercent in 0.0..100.0)
        change {
            val retained = it.pending.filterNot { old -> old.key == item.key }
            check(retained.size < 200) { "Playback sync queue is full" }
            it.copy(pending = retained + item)
        }
        attempt(item)
    }
    private suspend fun attempt(item: QueuedPlayback) {
        if (item.profileId != profile() || item.account != account(item.provider)) return
        val claimed = mutex.withLock { inFlightIds.add(item.id) }
        if (!claimed) return
        try {
            deliver(item)
            if (item.profileId != profile() || item.account != account(item.provider)) return
            change { it.copy(pending = it.pending.filterNot { old -> old.id == item.id },
                lastDelivered = it.lastDelivered + ("${item.profileId}:${item.provider}:${item.account}" to now())) }
        } catch (cancel: CancellationException) { throw cancel }
          catch (error: Throwable) {
            change { it.copy(pending = it.pending.map { old -> if(old.id == item.id)
                old.copy(attempts = old.attempts + 1, nextAttempt = now() + playbackRetryDelay(old.attempts), blocked = !playbackFailureIsRetryable(error)) else old }) }
            throw error
        } finally {
            mutex.withLock { inFlightIds.remove(item.id) }
        }
    }
    suspend fun retry(force: Boolean = false) {
        if (!drainMutex.tryLock()) return
        isRetrying.value = true
        try {
        val activeIds = mutex.withLock { inFlightIds.toSet() }
        state.value.pending.filter { it.id !in activeIds && it.profileId == profile() && it.account == account(it.provider) &&
            (force || (!it.blocked && it.nextAttempt <= now())) }.take(10).forEach { item ->
            // The item may have been superseded while a preceding network request ran.
            if (state.value.pending.any { it.id == item.id }) try { attempt(item) }
            catch (cancel: CancellationException) { throw cancel } catch (_: Exception) { }
        }
        } finally { isRetrying.value = false; drainMutex.unlock() }
    }
    suspend fun discardPending(id: Int) = change { it.copy(pending = it.pending.filterNot { p -> p.profileId == id }) }
    suspend fun removeProfile(id: Int) = change { it.copy(pending = it.pending.filterNot { p -> p.profileId == id }, lastDelivered = it.lastDelivered.filterKeys { key -> !key.startsWith("$id:") }) }
    suspend fun clear() = change { PlaybackQueueState() }
    fun clearInMemory() { state.value = PlaybackQueueState() }
}

private object DesktopPlaybackOutbox : TrackingProfileStore {
    override val providerId = TrackingProviderId.TRAKT // Registry store identity; entries carry their actual provider.
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val json = Json { ignoreUnknownKeys = true; encodeDefaults = true }
    private val store by lazy { DesktopStorage.store("cinema_playback_outbox") }
    @kotlin.concurrent.Volatile
    private var engineInitialized = false
    fun owner(provider: String): String? = when (provider) {
        "trakt" -> TraktAuthRepository.snapshot().takeIf { TrackingProviderRegistry.isAuthenticated(TrackingProviderId.TRAKT) }?.username?.let { "${TraktConfig.CLIENT_ID}:$it" }
        "simkl" -> SimklAuthRepository.snapshot().takeIf { TrackingProviderRegistry.isAuthenticated(TrackingProviderId.SIMKL) }?.accountId?.let { "${SimklConfig.CLIENT_ID}:$it" }
        else -> null
    }
    val engine by lazy {
        val payload = store.getString("queue")
        // Corruption is surfaced rather than silently dropping pending updates.
        val initial = payload?.takeIf { it.isNotBlank() }?.let { json.decodeFromString<PlaybackQueueState>(it) } ?: PlaybackQueueState()
        PlaybackOutboxEngine(initial, { store.putString("queue", json.encodeToString(it)) },
            { ProfileRepository.activeProfileId }, ::owner) { item ->
            val provider = TrackingProviderId.fromStorage(item.provider) ?: throw TrackingDeliveryException(400)
            val scrobbler = TrackingProviderRegistry.scrobbler(provider) ?: throw TrackingDeliveryException(401)
            scrobbler.scrobble(item.profileId, TrackingScrobbleAction.STOP, item.event)
        }.also { engineInitialized = true }
    }
    private var job: Job? = null
    @Synchronized fun start() {
        if (job != null) return
        TrackingProviderRegistry.registerProfileStore(this)
        job = scope.launch { while(isActive) { delay(15_000); try { engine.retry() } catch (cancel: CancellationException) { throw cancel } catch (_: Exception) { } } }
    }
    override fun onProfileChanged() = Unit
    override fun clearLocalState() {
        if (engineInitialized) {
            engine.clearInMemory()
        }
    }
    override fun removeStoredProfile(profileId: Int) {
        if (!engineInitialized && runCatching { store.getString("queue") }.getOrNull().isNullOrBlank()) {
            return
        }
        runCatching { runBlocking { engine.removeProfile(profileId) } }
    }
    fun retryNow() { scope.launch { engine.retry(force = true) } }
}
internal actual fun startPlaybackSyncRetries() { DesktopPlaybackOutbox.start() }
internal actual suspend fun deliverPlaybackUpdate(scrobbler: TrackingScrobbler, profileId: Int, action: TrackingScrobbleAction, event: TrackingScrobbleEvent) {
    if (scrobbler.providerId !in listOf(TrackingProviderId.TRAKT, TrackingProviderId.SIMKL)) {
        scrobbler.scrobble(profileId, action, event); return
    }
    DesktopPlaybackOutbox.start()
    if (DesktopPlaybackOutbox.owner(scrobbler.providerId.storageId) == null && TrackingProviderRegistry.isAuthenticated(scrobbler.providerId)) {
        when (scrobbler.providerId) {
            TrackingProviderId.TRAKT -> runCatching { TraktAuthRepository.refreshUserSettings(profileId) }
            TrackingProviderId.SIMKL -> runCatching { SimklAuthRepository.ensureUserSettingsLoaded() }
            else -> Unit
        }
        if (DesktopPlaybackOutbox.owner(scrobbler.providerId.storageId) == null) {
            throw TrackingDeliveryException(503)
        }
    }
    DesktopPlaybackOutbox.engine.submit(profileId, scrobbler.providerId.storageId, action, event) { scrobbler.scrobble(profileId, action, event) }
}
@Composable internal actual fun PlaybackSyncStatusCard() {
    val engine = remember { runCatching { DesktopPlaybackOutbox.engine }.getOrNull() }
    if (engine == null) {
        Text("Playback sync queue could not be read. Its local file was preserved; no pending updates were discarded.", color = MaterialTheme.colorScheme.error)
        return
    }
    val queue by engine.state.collectAsState()
    val retrying by engine.isRetrying.collectAsState()
    val scope = rememberCoroutineScope()
    var confirmDiscard by remember { mutableStateOf(false) }
    var queueActionError by remember { mutableStateOf(false) }
    val profiles by ProfileRepository.state.collectAsState()
    val connections by TrackingProviderRegistry.connectedProviderIds.collectAsState()
    val traktUi by TraktAuthRepository.uiState.collectAsState()
    val simklUi by SimklAuthRepository.uiState.collectAsState()
    @Suppress("UNUSED_VARIABLE")
    val accountIdentityTrigger = traktUi.username to simklUi.accountId
    val profileId = profiles.activeProfile?.profileIndex ?: ProfileRepository.activeProfileId
    if (confirmDiscard) AlertDialog(onDismissRequest = { confirmDiscard = false },
        title = { Text("Discard pending playback updates?") },
        text = { Text("Only this profile's unsent updates will be removed. Updates already being sent or accepted by a service cannot be undone here.") },
        confirmButton = { TextButton(onClick = { confirmDiscard = false; scope.launch(Dispatchers.IO) { try { engine.discardPending(profileId) } catch(cancel: CancellationException) { throw cancel } catch (_: Exception) { queueActionError = true } } }) { Text("Discard pending") } },
        dismissButton = { TextButton(onClick = { confirmDiscard = false }) { Text("Keep updates") } })
    OutlinedCard(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(18.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text("Playback sync", style = MaterialTheme.typography.titleMedium)
            Text("Your final playback progress is kept on this PC when a tracking service is unavailable. Cinema retries it when the original profile and provider account are connected.", style = MaterialTheme.typography.bodySmall)
            listOf(TrackingProviderId.TRAKT, TrackingProviderId.SIMKL).forEach { provider ->
                val pending = queue.pending.filter { it.profileId == profileId && it.provider == provider.storageId }
                val owner = DesktopPlaybackOutbox.owner(provider.storageId)
                val held = pending.count { it.account != owner }
                val last = owner?.let { queue.lastDelivered["$profileId:${provider.storageId}:$it"] }
                val date = last?.let { DateTimeFormatter.ofPattern("dd MMM HH:mm").withZone(ZoneId.systemDefault()).format(Instant.ofEpochMilli(it)) }
                Text("${provider.displayName} • ${if(provider in connections) "Connected" else "Not connected"} • ${pending.size} pending" +
                    (if(held > 0) " • $held held for original account" else if(pending.any { it.blocked }) " • Needs attention / reconnect" else if(pending.isNotEmpty()) " • Automatic retry with backoff" else "") +
                    (date?.let { "\nLast acknowledged playback update: $it" } ?: ""), style = MaterialTheme.typography.bodyMedium)
            }
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                TextButton(onClick = { DesktopPlaybackOutbox.retryNow() }, enabled = !retrying) { Text(if(retrying) "Retrying…" else "Retry pending updates now") }
                if(queue.pending.any { it.profileId == profileId }) TextButton(onClick = { confirmDiscard = true }) { Text("Discard this profile's pending updates") }
            }
            if(queueActionError) Text("The local queue could not be updated. Your pending updates were preserved.", color = MaterialTheme.colorScheme.error)
            if(queue.pending.size >= 200) Text("The retry queue is full. Retry or review pending updates before more can be saved.", color = MaterialTheme.colorScheme.error)
            Text("This shows playback uploads, not library refresh. Reconnect the original account to resume held updates. Nothing is sent to a different account.", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}
