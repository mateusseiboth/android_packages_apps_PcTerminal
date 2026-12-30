package org.lineageos.pcterminal.store

import android.content.Context
import android.content.Intent
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.ArrowDropDown
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.outlined.Apps
import androidx.compose.material.icons.outlined.Explore
import androidx.compose.material.icons.outlined.Layers
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Badge
import androidx.compose.material3.BadgedBox
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationRail
import androidx.compose.material3.NavigationRailItem
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.SnackbarDuration
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.SnackbarResult
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import org.lineageos.pcterminal.MainActivity
import org.lineageos.pcterminal.R
import org.lineageos.pcterminal.TerminalClipboard
import org.lineageos.pcterminal.core.Container

/**
 * The store's window (README, "App store", Layout): a slim rail (Explore, Installed with the updates badge), and the
 * page on a lighter sheet with the top bar (search, source filter, container), the setup notice, the page and the
 * running task at the bottom.
 */
@Composable
fun StoreWindow(viewModel: StoreViewModel) {
    val ui by viewModel.ui.collectAsStateWithLifecycle()
    val snackbar = remember { SnackbarHostState() }
    var details by remember { mutableStateOf<String?>(null) }
    val message = ui.message?.let { stringResource(it.text, it.name) }
    val detailsLabel = stringResource(R.string.store_details)
    LaunchedEffect(ui.message) {
        val shown = ui.message ?: return@LaunchedEffect
        if (message == null) return@LaunchedEffect
        val hasDetails = shown.details != null
        val result = snackbar.showSnackbar(
            message,
            actionLabel = detailsLabel.takeIf { hasDetails },
            withDismissAction = hasDetails,
            duration = SnackbarDuration.Long.takeIf { hasDetails } ?: SnackbarDuration.Short,
        )
        if (result == SnackbarResult.ActionPerformed) details = shown.details
        viewModel.onMessageShown()
    }
    details?.let { DetailsDialog(it) { details = null } }
    BackHandler(enabled = isBackShown(ui)) { goBack(ui, viewModel) }
    Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.surfaceContainer) {
        Box(Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.safeDrawing)) {
            Row(Modifier.fillMaxSize()) {
                StoreRail(ui, viewModel)
                Surface(Modifier.weight(1f).fillMaxHeight(), color = MaterialTheme.colorScheme.surface, shape = RoundedCornerShape(topStart = 24.dp)) {
                    Column(Modifier.fillMaxSize()) {
                        TopBar(ui, viewModel)
                        SetupBanner(ui, viewModel)
                        Box(Modifier.weight(1f).fillMaxWidth()) {
                            ui.details?.let { DetailsPage(it, ui, viewModel) } ?: TAB_PAGES.getValue(ui.tab)(ui, viewModel)
                        }
                        ui.task?.let { TaskBar(it, viewModel) }
                    }
                }
            }
            SnackbarHost(snackbar, Modifier.align(Alignment.BottomCenter))
        }
    }
}

/** What a failed task printed, to read, select or copy into a report. */
@Composable
private fun DetailsDialog(text: String, onDismiss: () -> Unit) {
    val context = LocalContext.current
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.store_details_title)) },
        text = {
            SelectionContainer(Modifier.heightIn(max = 360.dp).verticalScroll(rememberScrollState())) {
                Text(text, fontFamily = FontFamily.Monospace, style = MaterialTheme.typography.bodySmall)
            }
        },
        confirmButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.action_ok)) } },
        dismissButton = { TextButton(onClick = { TerminalClipboard(context).copy(text) }) { Text(stringResource(R.string.menu_copy)) } },
    )
}

private fun isBackShown(ui: StoreUi): Boolean = ui.details != null || (ui.tab == StoreTab.DISCOVER && ui.browse != null)

/** Back from an app's page, then from a whole list to Explore's home. */
private fun goBack(ui: StoreUi, viewModel: StoreViewModel) {
    if (ui.details != null) return viewModel.closeDetails()
    viewModel.closeBrowse()
}

private val TAB_PAGES: Map<StoreTab, @Composable (StoreUi, StoreViewModel) -> Unit> = mapOf(
    StoreTab.DISCOVER to { ui, vm -> DiscoverPage(ui, vm) },
    StoreTab.INSTALLED to { ui, vm -> InstalledPage(ui, vm) },
)

private class RailItem(val tab: StoreTab, val icon: ImageVector, val label: Int)

private val RAIL_ITEMS = listOf(
    RailItem(StoreTab.DISCOVER, Icons.Outlined.Explore, R.string.store_tab_explore),
    RailItem(StoreTab.INSTALLED, Icons.Outlined.Apps, R.string.store_tab_installed),
)

private val TAB_TITLES: Map<StoreTab, Int> = RAIL_ITEMS.associate { it.tab to it.label }

@Composable
private fun StoreRail(ui: StoreUi, viewModel: StoreViewModel) {
    NavigationRail(Modifier.width(88.dp), containerColor = MaterialTheme.colorScheme.surfaceContainer, windowInsets = WindowInsets(0)) {
        Spacer(Modifier.height(8.dp))
        RAIL_ITEMS.forEach { item ->
            val count = ui.updateCount.takeIf { item.tab == StoreTab.INSTALLED && it > 0 }
            NavigationRailItem(
                selected = ui.tab == item.tab,
                onClick = { viewModel.selectTab(item.tab) },
                icon = {
                    BadgedBox(badge = { count?.let { Badge { Text("$it") } } }) { Icon(item.icon, contentDescription = null) }
                },
                label = { Text(stringResource(item.label)) },
            )
        }
    }
}

// ---- top bar --------------------------------------------------------------------------------------

/** Search, the source filter and the container; on an app's page, back and where it was opened from. */
@Composable
private fun TopBar(ui: StoreUi, viewModel: StoreViewModel) {
    val details = ui.details
    Row(
        Modifier.fillMaxWidth().padding(start = 20.dp, end = 28.dp, top = 14.dp, bottom = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        if (isBackShown(ui)) IconButton(onClick = { goBack(ui, viewModel) }) { Icon(Icons.AutoMirrored.Filled.ArrowBack, stringResource(R.string.store_back)) }
        details?.let { Crumb(stringResource(TAB_TITLES.getValue(ui.tab)), it.details?.name ?: it.ref.name, Modifier.weight(1f)) }
        Box(Modifier.weight(1f).takeIf { details == null } ?: Modifier.width(300.dp)) {
            StoreSearch(ui, viewModel, Modifier.widthIn(max = 470.dp).fillMaxWidth())
        }
        if (details == null) SourceFilterRow(ui, viewModel)
        ContainerChip(ui, viewModel)
    }
}

@Composable
private fun Crumb(tab: String, name: String, modifier: Modifier) {
    Row(modifier, verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Text(tab, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1)
        Icon(Icons.AutoMirrored.Filled.KeyboardArrowRight, null, Modifier.size(16.dp), tint = MaterialTheme.colorScheme.onSurfaceVariant)
        Text(name, fontWeight = FontWeight.Medium, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

private val SEARCH_HINTS: Map<StoreTab, Int> = mapOf(
    StoreTab.DISCOVER to R.string.store_search_hint,
    StoreTab.INSTALLED to R.string.store_search_installed_hint,
)

/** Explore searches on Enter; Installed filters while typing. Each tab keeps its own text. */
@Composable
private fun StoreSearch(ui: StoreUi, viewModel: StoreViewModel, modifier: Modifier) {
    val initial = (ui.browse as? FeedSource.Search)?.query.takeIf { ui.tab == StoreTab.DISCOVER }.orEmpty()
    var text by rememberSaveable(ui.tab) { mutableStateOf(initial) }
    val isLive = ui.tab == StoreTab.INSTALLED
    SearchField(
        value = text,
        hint = stringResource(SEARCH_HINTS.getValue(ui.tab)),
        onValueChange = { value ->
            text = value
            if (isLive) viewModel.search(value)
        },
        onSearch = { viewModel.search(text) },
        onClear = {
            text = ""
            viewModel.search("")
        },
        modifier = modifier,
    )
}

@Composable
private fun SearchField(value: String, hint: String, onValueChange: (String) -> Unit, onSearch: () -> Unit, onClear: () -> Unit, modifier: Modifier) {
    val colors = MaterialTheme.colorScheme
    BasicTextField(
        value = value,
        onValueChange = onValueChange,
        modifier = modifier.height(44.dp),
        singleLine = true,
        textStyle = MaterialTheme.typography.bodyLarge.copy(color = colors.onSurface),
        cursorBrush = SolidColor(colors.primary),
        keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
        keyboardActions = KeyboardActions(onSearch = { onSearch() }),
        decorationBox = { field ->
            Row(
                Modifier.fillMaxSize().clip(CircleShape).background(colors.surfaceContainerHighest).padding(start = 16.dp, end = 4.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                Icon(Icons.Filled.Search, null, Modifier.size(20.dp), tint = colors.onSurfaceVariant)
                Box(Modifier.weight(1f), contentAlignment = Alignment.CenterStart) {
                    if (value.isEmpty()) Text(hint, color = colors.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    field()
                }
                if (value.isNotEmpty()) IconButton(onClick = onClear) { Icon(Icons.Filled.Close, stringResource(R.string.store_search_clear), Modifier.size(20.dp)) }
            }
        },
    )
}

/** All sources, Flathub, or the distro's repositories; only when the container has a distro the store knows. */
@Composable
private fun SourceFilterRow(ui: StoreUi, viewModel: StoreViewModel) {
    val info = ui.distroInfo ?: return
    val labels: Map<SourceFilter, String> = mapOf(
        SourceFilter.ALL to stringResource(R.string.store_source_all),
        SourceFilter.FLATHUB to stringResource(R.string.store_source_flathub),
        SourceFilter.DISTRO to info.label,
    )
    SingleChoiceSegmentedButtonRow {
        SourceFilter.entries.forEachIndexed { index, filter ->
            SegmentedButton(
                selected = ui.filter == filter,
                onClick = { viewModel.selectFilter(filter) },
                shape = SegmentedButtonDefaults.itemShape(index, SourceFilter.entries.size),
                label = { Text(labels.getValue(filter), maxLines = 1, overflow = TextOverflow.Ellipsis) },
            )
        }
    }
}

/** The container the apps go to: its mark, name and distro; a menu with more than one. */
@Composable
private fun ContainerChip(ui: StoreUi, viewModel: StoreViewModel) {
    val container = ui.containers.firstOrNull { it.name == ui.container } ?: return
    var isOpen by remember { mutableStateOf(false) }
    val canPick = ui.containers.size > 1 && ui.task == null
    Box {
        Row(
            Modifier.height(36.dp).clip(CircleShape).background(MaterialTheme.colorScheme.surfaceContainerHigh)
                .clickable(enabled = canPick) { isOpen = true }.padding(start = 10.dp, end = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            DistroMark(container.distro, 18.dp)
            Text(container.name, fontWeight = FontWeight.Medium, maxLines = 1)
            Text(describeRelease(container), color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, style = MaterialTheme.typography.bodyMedium)
            if (canPick) Icon(Icons.Filled.ArrowDropDown, stringResource(R.string.store_container, container.name), Modifier.size(18.dp))
        }
        DropdownMenu(expanded = isOpen, onDismissRequest = { isOpen = false }) {
            ui.containers.forEach { item ->
                DropdownMenuItem(
                    leadingIcon = { DistroMark(item.distro, 22.dp) },
                    text = {
                        Row(horizontalArrangement = Arrangement.spacedBy(10.dp), verticalAlignment = Alignment.CenterVertically) {
                            Text(item.name, fontWeight = FontWeight.Medium)
                            Text(describeRelease(item), color = MaterialTheme.colorScheme.onSurfaceVariant, style = MaterialTheme.typography.bodyMedium)
                        }
                    },
                    trailingIcon = { if (item.name == container.name) Icon(Icons.Filled.Check, null) },
                    onClick = {
                        isOpen = false
                        viewModel.selectContainer(item.name)
                    },
                )
            }
        }
    }
}

private fun describeRelease(container: Container): String = listOf(container.distro, container.release).filter { it.isNotBlank() }.joinToString(" ")

// ---- setup notice and running task ----------------------------------------------------------------

/** What keeps the container from taking Flathub's apps, and what to do about it. */
private class BannerSpec(
    val text: Int,
    val action: Int? = null,
    val isFlathubOnly: Boolean = false,
    val onAction: (StoreViewModel, Context) -> Unit = { _, _ -> },
)

/** Flatpak is missing: installable with the distribution's packages, or not. The distro's own packages still work. */
private val MISSING_BANNERS: Map<Boolean, BannerSpec> = mapOf(
    true to BannerSpec(R.string.store_flatpak_missing, R.string.store_flatpak_install, isFlathubOnly = true) { vm, _ -> vm.installFlatpak() },
    false to BannerSpec(R.string.store_flatpak_unsupported, isFlathubOnly = true),
)

private val BANNERS: Map<Class<out Setup>, (Setup) -> BannerSpec?> = mapOf(
    Setup.Checking::class.java to { _ -> BannerSpec(R.string.store_setup_checking) },
    Setup.Ready::class.java to { _ -> null },
    Setup.NoDaemon::class.java to { _ -> BannerSpec(R.string.store_no_daemon) },
    Setup.NoContainers::class.java to { _ ->
        BannerSpec(R.string.store_no_containers, R.string.store_open_terminal) { _, context ->
            context.startActivity(Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        }
    },
    Setup.FlatpakMissing::class.java to { setup -> MISSING_BANNERS.getValue((setup as Setup.FlatpakMissing).canInstall) },
    Setup.Failed::class.java to { _ -> BannerSpec(R.string.store_setup_error, isFlathubOnly = true) },
)

@Composable
private fun SetupBanner(ui: StoreUi, viewModel: StoreViewModel) {
    val spec = BANNERS[ui.setup.javaClass]?.invoke(ui.setup)?.takeUnless { it.isFlathubOnly && !ui.shows(AppSource.FLATHUB) } ?: return
    val context = LocalContext.current
    val colors = MaterialTheme.colorScheme
    val isChecking = ui.setup == Setup.Checking
    Row(
        Modifier.padding(horizontal = 28.dp, vertical = 6.dp).fillMaxWidth().clip(RoundedCornerShape(20.dp))
            .background(colors.secondaryContainer).padding(horizontal = 18.dp, vertical = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        if (isChecking) CircularProgressIndicator(Modifier.size(22.dp), strokeWidth = 2.dp)
        if (!isChecking) Icon(Icons.Outlined.Layers, null, tint = colors.onSecondaryContainer)
        Text(stringResource(spec.text), Modifier.weight(1f), color = colors.onSecondaryContainer)
        spec.action?.let { action ->
            Button(onClick = { spec.onAction(viewModel, context) }, enabled = ui.task == null) { Text(stringResource(action)) }
        }
    }
}

private val TASK_TEXTS: Map<TaskKind, Int> = mapOf(
    TaskKind.SETUP to R.string.store_setup_running,
    TaskKind.INSTALL to R.string.store_install_running,
    TaskKind.UPDATE to R.string.store_update_running,
    TaskKind.UPDATE_ALL to R.string.store_update_all_running,
    TaskKind.SYSTEM_UPDATE to R.string.store_system_update_running,
    TaskKind.REMOVE to R.string.store_remove_running,
    TaskKind.OPEN to R.string.store_open_running,
)

/** What runs now, how far it is, and Stop while its tool still allows it. */
@Composable
private fun TaskBar(task: StoreTask, viewModel: StoreViewModel) {
    Row(
        Modifier.fillMaxWidth().background(MaterialTheme.colorScheme.surfaceContainerLow).padding(start = 28.dp, end = 20.dp, top = 8.dp, bottom = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(16.dp),
    ) {
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(stringResource(TASK_TEXTS.getValue(task.kind), task.name), style = MaterialTheme.typography.bodyMedium)
            task.progress?.let { progress -> LinearProgressIndicator(progress = { progress }, modifier = Modifier.fillMaxWidth()) }
                ?: LinearProgressIndicator(Modifier.fillMaxWidth())
        }
        if (task.canCancel) TextButton(onClick = viewModel::cancelTask) { Text(stringResource(R.string.store_stop)) }
    }
}
