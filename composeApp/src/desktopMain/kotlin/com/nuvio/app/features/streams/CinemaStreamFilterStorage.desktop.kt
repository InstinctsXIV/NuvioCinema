package com.nuvio.app.features.streams

import com.nuvio.app.core.storage.DesktopStorage
import com.nuvio.app.core.storage.ProfileScopedKey

internal actual object CinemaStreamFilterStorage {
    private val store = DesktopStorage.store("nuvio_stream_filters")

    actual fun loadPayload(): String? =
        store.getString(ProfileScopedKey.of("cinema_stream_filter"))

    actual fun savePayload(payload: String?) {
        store.putString(ProfileScopedKey.of("cinema_stream_filter"), payload)
    }
}
