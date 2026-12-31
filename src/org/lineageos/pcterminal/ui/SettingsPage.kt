package org.lineageos.pcterminal.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import org.lineageos.pcterminal.R
import org.lineageos.pcterminal.TerminalUi
import org.lineageos.pcterminal.TerminalViewModel
import org.lineageos.pcterminal.core.FeaturesUpdate

/** The app's own settings (README, "The app"). */
@Composable
fun SettingsPage(ui: TerminalUi, viewModel: TerminalViewModel) {
    Page {
        item { Text(stringResource(R.string.settings_title), style = MaterialTheme.typography.headlineSmall) }
        item {
            Card(Modifier.fillMaxWidth()) {
                Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        Text(stringResource(R.string.setting_shift_arrows), Modifier.weight(1f))
                        Switch(checked = ui.isShiftArrowsSwitchingTabs, onCheckedChange = viewModel::setShiftArrowsSwitchingTabs)
                    }
                    Text(
                        stringResource(R.string.setting_shift_arrows_hint),
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        Text(stringResource(R.string.setting_osc52_read), Modifier.weight(1f))
                        Switch(checked = ui.isClipboardReadAllowed, onCheckedChange = viewModel::setClipboardReadAllowed)
                    }
                    Text(
                        stringResource(R.string.setting_osc52_read_hint),
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        Text(stringResource(R.string.setting_linux_updates), Modifier.weight(1f))
                        Switch(checked = ui.isCheckingUpdatesDaily, onCheckedChange = viewModel::setCheckingUpdatesDaily)
                    }
                    Text(
                        stringResource(R.string.setting_linux_updates_hint),
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
            }
        }
        ui.features?.let { features -> item { ScreenReaderCard(features.isScreenReader, viewModel) } }
        item { LinuxBrowserCard(ui.containers) }
        item { AntigravityCard(ui, viewModel) }
    }
}

/** Orca and eSpeak NG in the containers (README, "Screen reader"); off by default, on by itself while TalkBack is on. */
@Composable
private fun ScreenReaderCard(isOn: Boolean, viewModel: TerminalViewModel) {
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(R.string.feature_screen_reader), Modifier.weight(1f))
                Switch(checked = isOn, onCheckedChange = { viewModel.setFeatures(FeaturesUpdate(isScreenReader = it)) })
            }
            Text(
                stringResource(R.string.feature_screen_reader_hint),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
}

@Composable
private fun AntigravityCard(ui: TerminalUi, viewModel: TerminalViewModel) {
    val selected = ui.features?.antigravity
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text(stringResource(R.string.setting_antigravity_title), style = MaterialTheme.typography.titleMedium)
            Text(
                stringResource(R.string.setting_antigravity_hint),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            if (ui.containers.isEmpty()) {
                Text(
                    stringResource(R.string.setting_antigravity_no_containers),
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            } else {
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    ChoiceButton(
                        label = stringResource(R.string.setting_antigravity_off),
                        isSelected = selected == null,
                        onClick = { viewModel.setFeatures(FeaturesUpdate(antigravity = "")) },
                    )
                    ui.containers.forEach { container ->
                        ChoiceButton(
                            label = container.name,
                            isSelected = selected == container.name,
                            onClick = { viewModel.setFeatures(FeaturesUpdate(antigravity = container.name)) },
                        )
                    }
                }
            }
        }
    }
}

@Composable
internal fun ChoiceButton(label: String, isSelected: Boolean, onClick: () -> Unit) {
    if (isSelected) {
        Button(onClick = onClick) { Text(label) }
    } else {
        OutlinedButton(onClick = onClick) { Text(label) }
    }
}
