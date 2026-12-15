package com.nuvio.app.features.tracking

import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.unit.dp
import com.nuvio.app.isDesktop

@Composable
internal fun TrackingSetupCard() {
    if (!isDesktop) return
    val uriHandler = LocalUriHandler.current
    var error by remember { mutableStateOf(false) }
    OutlinedCard(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(18.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Text("Connect your tracking services", style = MaterialTheme.typography.titleMedium)
            Text("Register Nuvio Cinema once in each service, then add its public client ID to the setup file. Restart Cinema after editing. You will authorize your account on the service’s own website.",
                style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            Text(trackingSetupFilePath().orEmpty(), style = MaterialTheme.typography.bodySmall)
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                TextButton(onClick = { uriHandler.openUri("https://app.trakt.tv/oauth/applications") }) { Text("Trakt registration") }
                TextButton(onClick = { uriHandler.openUri("https://simkl.com/settings/developer/") }) { Text("Simkl registration") }
                TextButton(onClick = { error = runCatching { openTrackingSetupFolder() }.isFailure }) { Text("Open setup folder") }
            }
            Text("Trakt: device-code authorization. Simkl: register an AUTH V2 desktop app with redirect http://127.0.0.1:47623/oauth/simkl. No client secret or password belongs in the file.",
                style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            if (error) Text("Could not open the folder. Use the path above to create tracking-clients.properties manually.", color = MaterialTheme.colorScheme.error)
        }
    }
}
