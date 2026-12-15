package com.nuvio.app.features.tracking

import androidx.compose.runtime.Composable

internal class TrackingDeliveryException(val status: Int? = null) : Exception("Tracking update was not acknowledged")
internal expect suspend fun deliverPlaybackUpdate(scrobbler: TrackingScrobbler, profileId: Int, action: TrackingScrobbleAction, event: TrackingScrobbleEvent)
internal expect fun startPlaybackSyncRetries()
@Composable internal expect fun PlaybackSyncStatusCard()
