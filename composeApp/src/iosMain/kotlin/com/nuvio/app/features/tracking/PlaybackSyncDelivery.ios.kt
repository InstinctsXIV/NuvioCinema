package com.nuvio.app.features.tracking
import androidx.compose.runtime.Composable
internal actual suspend fun deliverPlaybackUpdate(scrobbler: TrackingScrobbler, profileId: Int, action: TrackingScrobbleAction, event: TrackingScrobbleEvent) { scrobbler.scrobble(profileId, action, event) }
internal actual fun startPlaybackSyncRetries() = Unit
@Composable internal actual fun PlaybackSyncStatusCard() = Unit
