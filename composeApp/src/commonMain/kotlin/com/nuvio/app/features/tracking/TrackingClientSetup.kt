package com.nuvio.app.features.tracking

/** Public application configuration; user tokens belong in each provider's profile store. */
internal expect fun trackingClientSetting(name: String, fallback: String): String
internal expect fun trackingSetupFilePath(): String?
internal expect fun openTrackingSetupFolder()

internal expect object TrackingBrowserCallback {
    fun listen(redirectUri: String, onCallback: (String) -> Unit): Boolean
    fun cancel(redirectUri: String)
}
