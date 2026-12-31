package org.lineageos.pcterminal.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.items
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
import org.lineageos.pcterminal.core.Container
import org.lineageos.pcterminal.core.Features
import org.lineageos.pcterminal.core.FeaturesUpdate
import org.lineageos.pcterminal.core.Formats
import org.lineageos.pcterminal.core.UsbDevice
import org.lineageos.pcterminal.core.UsbDisk

/** The USB devices and drives that can be given to a container (README, "USB devices and drives"). */
@Composable
fun DevicesPage(ui: TerminalUi, viewModel: TerminalViewModel) {
    ErrorBanner(ui.error, viewModel::onErrorShown)
    Page {
        item { Text(stringResource(R.string.devices_title), style = MaterialTheme.typography.headlineSmall) }
        if (ui.containers.isEmpty()) item { Text(stringResource(R.string.devices_no_containers)) }
        ui.features?.let { features -> item { FeaturesCard(features, viewModel) } }
        item { Text(stringResource(R.string.devices_usb_heading), style = MaterialTheme.typography.titleMedium) }
        if (ui.usbDevices.isEmpty()) item { Text(stringResource(R.string.devices_empty)) }
        items(ui.usbDevices, key = { "usb-${it.bus}-${it.dev}" }) { UsbDeviceCard(it, ui, viewModel) }
        item { Text(stringResource(R.string.devices_drives_heading), style = MaterialTheme.typography.titleMedium) }
        if (ui.usbDisks.isEmpty()) item { Text(stringResource(R.string.devices_drives_empty)) }
        items(ui.usbDisks, key = { "disk-${it.name}" }) { DiskCard(it, ui, viewModel) }
    }
}

@Composable
private fun Subtitle(text: String) {
    Text(text, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
}

/** One button per container, each doing [onPick] with that container. */
@Composable
private fun ContainerButtons(containers: List<Container>, busy: Set<String>, label: Int, onPick: (String) -> Unit) {
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        containers.forEach { container ->
            OutlinedButton(onClick = { onPick(container.name) }, enabled = container.name !in busy) {
                Text(stringResource(label, container.name))
            }
        }
    }
}

@Composable
private fun UsbDeviceCard(device: UsbDevice, ui: TerminalUi, viewModel: TerminalViewModel) {
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text(device.name, style = MaterialTheme.typography.titleMedium)
            Subtitle(stringResource(R.string.device_ids, device.id, device.bus, device.dev))
            val holder = device.container
            when {
                device.isAutomatic -> Subtitle(stringResource(R.string.device_automatic))
                holder != null -> {
                    Subtitle(stringResource(R.string.device_shared, holder))
                    OutlinedButton(onClick = { viewModel.unshareUsbDevice(holder, device) }, enabled = holder !in ui.busy) {
                        Text(stringResource(R.string.action_stop_sharing))
                    }
                }
                device.isAndroidMounted -> Subtitle(stringResource(R.string.device_android_drive))
                else -> ContainerButtons(ui.containers, ui.busy, R.string.action_share_with) { viewModel.shareUsbDevice(it, device) }
            }
        }
    }
}

@Composable
private fun DiskCard(disk: UsbDisk, ui: TerminalUi, viewModel: TerminalViewModel) {
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text(disk.model.ifBlank { disk.name }, style = MaterialTheme.typography.titleMedium)
            Subtitle(stringResource(R.string.disk_summary, disk.name, Formats.formatBytes(disk.bytes)))
            if (disk.partitions.isNotEmpty()) Subtitle(stringResource(R.string.disk_partitions, disk.partitions.joinToString(", ")))
            val holder = disk.container
            if (holder == null) {
                if (disk.isAndroidMounted) Subtitle(stringResource(R.string.disk_android))
                ContainerButtons(ui.containers, ui.busy, R.string.action_give_disk) { viewModel.giveDisk(it, disk) }
            } else {
                Subtitle(stringResource(R.string.disk_held, holder))
                OutlinedButton(onClick = { viewModel.takeDisk(holder, disk) }, enabled = holder !in ui.busy) {
                    Text(stringResource(R.string.action_give_back))
                }
            }
        }
    }
}

/** The switches of the containers: game controllers, KVM, the other host devices and the VPN (README, "Gamepads, KVM and the VPN"). */
@Composable
private fun FeaturesCard(features: Features, viewModel: TerminalViewModel) {
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text(stringResource(R.string.features_heading), style = MaterialTheme.typography.titleMedium)
            FeatureRow(R.string.feature_gamepads, features.isGamepads, true) { viewModel.setFeatures(FeaturesUpdate(isGamepads = it)) }
            FeatureRow(R.string.feature_kvm, features.isKvm, features.isKvmAvailable) { viewModel.setFeatures(FeaturesUpdate(isKvm = it)) }
            if (!features.isKvmAvailable) Subtitle(stringResource(R.string.feature_kvm_missing))
            FeatureRow(R.string.feature_vpn, features.isVpnFollowed, true) { viewModel.setFeatures(FeaturesUpdate(isVpnFollowed = it)) }
            FeatureRow(R.string.feature_kfd, features.isKfd, features.isKfdAvailable) { viewModel.setFeatures(FeaturesUpdate(isKfd = it)) }
            if (!features.isKfdAvailable) Subtitle(stringResource(R.string.feature_kfd_missing))
            FeatureRow(R.string.feature_uinput, features.isUinput, true) { viewModel.setFeatures(FeaturesUpdate(isUinput = it)) }
            Subtitle(stringResource(R.string.feature_uinput_hint))
            FeatureRow(R.string.feature_tun, features.isTun, true) { viewModel.setFeatures(FeaturesUpdate(isTun = it)) }
        }
    }
}

@Composable
private fun FeatureRow(label: Int, isOn: Boolean, isEnabled: Boolean, onChange: (Boolean) -> Unit) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Text(stringResource(label), Modifier.weight(1f))
        Switch(checked = isOn, onCheckedChange = onChange, enabled = isEnabled)
    }
}
