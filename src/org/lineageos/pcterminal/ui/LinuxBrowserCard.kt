package org.lineageos.pcterminal.ui

import android.app.role.RoleManager
import android.content.Context
import android.content.Intent
import android.provider.Settings
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.ActivityResultLauncher
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Card
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.lineageos.pcterminal.R
import org.lineageos.pcterminal.browser.LinuxBrowserPrefs
import org.lineageos.pcterminal.browser.LinuxLinks
import org.lineageos.pcterminal.core.Container
import org.lineageos.pcterminal.core.DesktopApp
import org.lineageos.pcterminal.core.LinuxBrowser

/**
 * "Open web links in a Linux browser" (README, "Linux browser"), off by default: the switch turns the LinuxBrowser
 * alias on and offers to make it Android's browser; then the container and its browser.
 */
@Composable
fun LinuxBrowserCard(containers: List<Container>) {
    val context = LocalContext.current
    val prefs = remember { LinuxBrowserPrefs(context) }
    var isOn by remember { mutableStateOf(prefs.isOn) }
    var chosenContainer by remember { mutableStateOf(prefs.container) }
    var chosenBrowser by remember { mutableStateOf(prefs.browser) }
    var browsers by remember { mutableStateOf(emptyList<DesktopApp>()) }
    val names = containers.map { it.name }
    val container = LinuxBrowser.containerOf(names, chosenContainer)
    val defaultBrowser = rememberLauncherForActivityResult(ActivityResultContracts.StartActivityForResult()) { }
    LaunchedEffect(isOn, container) {
        browsers = container?.takeIf { isOn }?.let { withContext(Dispatchers.IO) { LinuxLinks.findBrowsers(it) } }.orEmpty()
    }
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(R.string.linux_browser_title), Modifier.weight(1f))
                Switch(
                    checked = isOn,
                    onCheckedChange = { on ->
                        prefs.isOn = on
                        isOn = on
                        if (on) offerDefaultBrowser(context, defaultBrowser)
                    },
                )
            }
            Hint(stringResource(R.string.linux_browser_hint))
            if (isOn) {
                Choices(
                    names,
                    container,
                    browsers,
                    chosenBrowser,
                    onContainer = { name ->
                        // Another container has other browsers: its own default until one is picked.
                        prefs.container = name
                        prefs.browser = null
                        chosenContainer = name
                        chosenBrowser = null
                    },
                    onBrowser = { id ->
                        prefs.browser = id
                        chosenBrowser = id
                    },
                )
                OutlinedButton(onClick = { offerDefaultBrowser(context, defaultBrowser) }) {
                    Text(stringResource(R.string.linux_browser_default_apps))
                }
            }
        }
    }
}

// The container (the first one until the person picks) and its browser (xdg-open until the person picks).
@Composable
private fun Choices(
    names: List<String>,
    container: String?,
    browsers: List<DesktopApp>,
    chosenBrowser: String?,
    onContainer: (String) -> Unit,
    onBrowser: (String?) -> Unit,
) {
    if (container == null) return Hint(stringResource(R.string.linux_browser_no_containers))
    Text(stringResource(R.string.linux_browser_container), style = MaterialTheme.typography.titleSmall)
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        names.forEach { name -> ChoiceButton(label = name, isSelected = name == container) { onContainer(name) } }
    }
    val browser = LinuxBrowser.browserOf(browsers, chosenBrowser)
    Text(stringResource(R.string.linux_browser_app), style = MaterialTheme.typography.titleSmall)
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        ChoiceButton(label = stringResource(R.string.linux_browser_system_default), isSelected = browser == null) { onBrowser(null) }
        browsers.forEach { app -> ChoiceButton(label = app.name, isSelected = app == browser) { onBrowser(app.id) } }
    }
}

@Composable
private fun Hint(text: String) {
    Text(text, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
}

// Android's own question "set as default browser" while the role is not ours; else its Default apps page.
private fun offerDefaultBrowser(context: Context, launcher: ActivityResultLauncher<Intent>) {
    val roles = context.getSystemService(RoleManager::class.java)
    val request = roles
        ?.takeIf { it.isRoleAvailable(RoleManager.ROLE_BROWSER) && !it.isRoleHeld(RoleManager.ROLE_BROWSER) }
        ?.createRequestRoleIntent(RoleManager.ROLE_BROWSER)
    runCatching { launcher.launch(request ?: Intent(Settings.ACTION_MANAGE_DEFAULT_APPS_SETTINGS)) }
}
