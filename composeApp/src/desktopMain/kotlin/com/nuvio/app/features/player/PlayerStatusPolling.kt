package com.nuvio.app.features.player
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** JNI/MPV property reads can block independently of video decoding. Never run them on the UI dispatcher. */
internal suspend fun <T> readPlayerStatusOffUi(read: () -> T): T = withContext(Dispatchers.IO) { read() }
