package com.nuvio.app.features.streams

internal expect object CinemaStreamFilterStorage {
    fun loadPayload(): String?
    fun savePayload(payload: String?)
}
