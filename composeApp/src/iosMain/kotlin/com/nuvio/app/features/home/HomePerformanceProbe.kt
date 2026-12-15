package com.nuvio.app.features.home

import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.runtime.Composable

/** Opt-in developer probe; inactive in normal app use. */
@Composable
internal actual fun HomePerformanceProbe(state: LazyListState, ready: Boolean) = Unit
