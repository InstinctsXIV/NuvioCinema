package com.nuvio.app.features.tracking
internal actual fun trackingClientSetting(name: String, fallback: String): String = fallback
internal actual fun trackingSetupFilePath(): String? = null
internal actual fun openTrackingSetupFolder() = Unit
internal actual object TrackingBrowserCallback {
    actual fun listen(redirectUri: String, onCallback: (String) -> Unit): Boolean = false
    actual fun cancel(redirectUri: String) = Unit
}
