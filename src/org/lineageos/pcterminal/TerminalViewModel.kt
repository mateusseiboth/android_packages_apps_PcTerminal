package org.lineageos.pcterminal

import android.app.Application
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.DocumentsContract
import android.os.UserManager
import android.system.Os
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import java.io.FileDescriptor
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import org.lineageos.pcterminal.core.Container
import org.lineageos.pcterminal.core.ContainerClient
import org.lineageos.pcterminal.core.ContainerError
import org.lineageos.pcterminal.core.ContainerState
import org.lineageos.pcterminal.core.CpuReading
import org.lineageos.pcterminal.core.DaemonResult
import org.lineageos.pcterminal.core.DistroGroup
import org.lineageos.pcterminal.core.DistroImage
import org.lineageos.pcterminal.core.Features
import org.lineageos.pcterminal.core.FeaturesUpdate
import org.lineageos.pcterminal.core.Formats
import org.lineageos.pcterminal.core.ImageIndex
import org.lineageos.pcterminal.core.MicrophoneChoice
import org.lineageos.pcterminal.core.Names
import org.lineageos.pcterminal.core.ProgramClipboard
import org.lineageos.pcterminal.core.Tabs
import org.lineageos.pcterminal.core.UsbDevice
import org.lineageos.pcterminal.core.UpdateStatus
import org.lineageos.pcterminal.core.UsbDisk
import org.lineageos.pcterminal.core.toProvisionError
import org.lineageos.pcterminal.core.valueOrNull
import org.lineageos.pcterminal.updates.LinuxUpdatePrefs
import org.lineageos.pcterminal.updates.LinuxUpdates

enum class Page { LOADING, PICKER, INSTALL, MANAGE, DEVICES, SETTINGS, TERMINAL }

sealed interface Catalog {
    data object Loading : Catalog
    data class Loaded(val groups: List<DistroGroup>) : Catalog
    data object Failed : Catalog
}

sealed interface InstallState {
    data class Running(val name: String, val step: InstallStep?) : InstallState
    data class Failed(val failure: InstallFailure) : InstallState
}

/** An export or an import running (README, "Backup and restore"); [bytes] and [files] are what it has done. */
data class BackupState(val container: String?, val isExport: Boolean, val bytes: Long = 0, val files: Long = 0)

/** What the resources line of a running container shows. */
data class Usage(val memoryBytes: Long?, val cpuPercent: Double?, val pids: Long?, val diskBytes: Long?)

data class TerminalUi(
    val page: Page = Page.LOADING,
    val containers: List<Container> = emptyList(),
    val tabs: Tabs<TerminalTab> = Tabs(),
    val catalog: Catalog = Catalog.Loading,
    val install: InstallState? = null,
    val usage: Map<String, Usage> = emptyMap(),
    val error: ContainerError? = null,
    val busy: Set<String> = emptySet(),
    /** The PC's administrators get a shell on Android itself. */
    val canOpenAndroidShell: Boolean = false,
    val usbDevices: List<UsbDevice> = emptyList(),
    val usbDisks: List<UsbDisk> = emptyList(),
    val features: Features? = null,
    val backup: BackupState? = null,
    /** Shift+Left and Shift+Right switch tabs (Settings page); off, programs in the terminal get them. */
    val isShiftArrowsSwitchingTabs: Boolean = false,
    /** Programs in the terminal may read the clipboard with OSC 52 (Settings page); setting it is always allowed. */
    val isClipboardReadAllowed: Boolean = false,
    /** The daily check of the running containers' packages (Settings page, README "Linux updates"); off by default. */
    val isCheckingUpdatesDaily: Boolean = false,
    /** The last update check of each container, read while the Manage page shows. */
    val updates: Map<String, UpdateStatus> = emptyMap(),
)

/** The tab of the Android shell: no container can have this name (they are lower case). */
const val ANDROID_SHELL = "Android"

/** The containers, the open shells and the install, for one window. */
class TerminalViewModel(application: Application) : AndroidViewModel(application) {
    private val settings = application.getSharedPreferences(SETTINGS_PREFS, Context.MODE_PRIVATE)
    private val state = MutableStateFlow(
        TerminalUi(
            canOpenAndroidShell = runCatching {
                application.getSystemService(UserManager::class.java)?.isAdminUser == true
            }.getOrDefault(false),
            isShiftArrowsSwitchingTabs = settings.getBoolean(KEY_SHIFT_ARROWS_SWITCH_TABS, false),
            isClipboardReadAllowed = settings.getBoolean(KEY_CLIPBOARD_READ, false),
            isCheckingUpdatesDaily = LinuxUpdatePrefs(application).isCheckingDaily,
        )
    )
    val ui: StateFlow<TerminalUi> = state
    private val installer = Installer(application.cacheDir)
    private var lastSize = DEFAULT_ROWS to DEFAULT_COLS
    private var usageJob: Job? = null
    private var devicesJob: Job? = null
    private val handoff = DiskHandoff.of(application)
    private val cpuReadings = mutableMapOf<String, CpuReading>()
    private var backupClient: ContainerClient<FileDescriptor>? = null

    @Volatile
    private var requestedPage: Page? = null

    val userName: String = Names.buildUserName(application.getSystemService(UserManager::class.java)?.userName.orEmpty())

    init {
        viewModelScope.launch(Dispatchers.IO) { onLaunch() }
        DiskReturnService.start(application)
        NetworkPolicyService.start(application)
    }

    private fun onLaunch() {
        val result = DaemonConnection.withClient { it.list() }
        val containers = result.valueOrNull() ?: return state.update { it.copy(page = Page.PICKER, error = ContainerError.UNREACHABLE) }
        state.update { it.copy(containers = containers) }
        followAndroidScreenReader()
        // Always the containers page, also with one container or none: the Android shell is there; or the page a
        // notification asked for.
        openPage(requestedPage ?: Page.PICKER)
    }

    /** [page] now, or once the containers are loaded (a notification may open the app). */
    fun showWhenLoaded(page: Page) {
        requestedPage = page
        if (state.value.page != Page.LOADING) openPage(page)
    }

    // The Install page also loads the catalog.
    private fun openPage(page: Page) = PAGE_OPENERS[page]?.invoke(this) ?: show(page)

    // ---- pages ---------------------------------------------------------------------------

    fun show(page: Page) {
        state.update { it.copy(page = page, error = null) }
        if (page == Page.MANAGE) watchUsage() else stopUsage()
        if (page == Page.DEVICES) watchDevices() else stopDevices()
        if (page == Page.SETTINGS) loadFeatures()
    }

    private fun loadFeatures() {
        viewModelScope.launch(Dispatchers.IO) {
            DaemonConnection.withClient { it.features() }.valueOrNull()?.let { features ->
                state.update { it.copy(features = features) }
            }
        }
    }

    fun showInstall() {
        show(Page.INSTALL)
        if (state.value.catalog is Catalog.Loaded) return
        state.update { it.copy(catalog = Catalog.Loading) }
        viewModelScope.launch(Dispatchers.IO) {
            val catalog = runCatching { Catalog.Loaded(ImageIndex.groupByDistro(installer.fetchImages())) }.getOrElse { Catalog.Failed }
            state.update { it.copy(catalog = catalog) }
        }
    }

    fun onBack() = show(if (state.value.tabs.items.isEmpty()) Page.PICKER else Page.TERMINAL)

    fun onErrorShown() = state.update { it.copy(error = null) }

    // ---- settings ------------------------------------------------------------------------

    fun setShiftArrowsSwitchingTabs(isOn: Boolean) {
        settings.edit().putBoolean(KEY_SHIFT_ARROWS_SWITCH_TABS, isOn).apply()
        state.update { it.copy(isShiftArrowsSwitchingTabs = isOn) }
    }

    fun setClipboardReadAllowed(isOn: Boolean) {
        settings.edit().putBoolean(KEY_CLIPBOARD_READ, isOn).apply()
        state.update { it.copy(isClipboardReadAllowed = isOn) }
    }

    fun setCheckingUpdatesDaily(isOn: Boolean) {
        LinuxUpdates.schedule(getApplication(), isOn)
        state.update { it.copy(isCheckingUpdatesDaily = isOn) }
    }

    /** OSC 52 of every tab: the system clipboard, read only while the switch allows it. */
    private val programClipboard = object : ProgramClipboard {
        private val clipboard = TerminalClipboard(application)

        override fun write(text: String) = clipboard.copy(text)

        override fun read(): String? = if (state.value.isClipboardReadAllowed) clipboard.readText() else null
    }

    private fun openTab(container: String, isRoot: Boolean, pty: FileDescriptor, rows: Int, cols: Int) =
        addTab(TerminalTab(container, isRoot, pty, rows, cols, ::sendResize, programClipboard))

    fun refresh() {
        viewModelScope.launch(Dispatchers.IO) { reloadContainers() }
    }

    private fun reloadContainers() {
        val result = DaemonConnection.withClient { it.list() }
        state.update { ui -> result.valueOrNull()?.let { ui.copy(containers = it) } ?: ui.copy(error = ContainerError.UNREACHABLE) }
        if (result is DaemonResult.Ok) AntigravityProvider.notifyChange(getApplication())
    }

    // ---- shells --------------------------------------------------------------------------

    /** A shell of [name], in [cwd] (a folder inside the container) or the home. */
    fun openShell(name: String, asRoot: Boolean, cwd: String? = null) {
        viewModelScope.launch(Dispatchers.IO) {
            withBusy(name) {
                val (rows, cols) = lastSize
                startCompositor()
                val dns = findDnsServers(getApplication())
                val vpn = findVpnNetwork(getApplication())
                val opened = DaemonConnection.withClient { client ->
                    // A stopped container starts here with the network's name servers.
                    client.start(name, dns, vpn)
                    client.openShell(name, rows, cols, asRoot, cwd = cwd)
                }
                when (val result = opened) {
                    is DaemonResult.Ok -> openTab(name, asRoot, result.value.pty, rows, cols)
                    is DaemonResult.Failed -> state.update { it.copy(error = result.error) }
                }
                reloadContainers()
            }
        }
    }

    /**
     * A Linux app made for a terminal (Terminal=true in its desktop entry), opened from the launcher by the
     * compositor: [argv] runs in a new tab of [name], in [cwd] or the home. The tab closes when it ends.
     */
    fun runCommand(name: String, argv: List<String>, cwd: String?) {
        if (argv.isEmpty()) return
        viewModelScope.launch(Dispatchers.IO) {
            withBusy(name) {
                val (rows, cols) = lastSize
                val dns = findDnsServers(getApplication())
                val vpn = findVpnNetwork(getApplication())
                val opened = DaemonConnection.withClient { client ->
                    client.start(name, dns, vpn)
                    client.openShell(name, rows, cols, argv = argv, cwd = cwd)
                }
                when (val result = opened) {
                    is DaemonResult.Ok -> openTab(name, false, result.value.pty, rows, cols)
                    is DaemonResult.Failed -> state.update { it.copy(error = result.error) }
                }
            }
        }
    }

    /** A shell on Android itself, as adb shell gives it: su takes it to root. */
    fun openAndroidShell() {
        if (!state.value.canOpenAndroidShell) return
        viewModelScope.launch(Dispatchers.IO) {
            val (rows, cols) = lastSize
            when (val result = DaemonConnection.withClient { it.openAndroidShell(rows, cols) }) {
                is DaemonResult.Ok -> openTab(ANDROID_SHELL, false, result.value.pty, rows, cols)
                is DaemonResult.Failed -> state.update { it.copy(error = result.error) }
            }
        }
    }

    /**
     * The Wayland compositor serves the container's graphical apps. It starts on its own at login only once
     * the person opened a Linux app (apps of a new user stay stopped until then), so a shell starts it too.
     */
    private fun startCompositor() {
        val intent = Intent().setClassName(COMPOSITOR_PACKAGE, COMPOSITOR_SERVICE)
        runCatching { getApplication<Application>().startService(intent) }
    }

    private fun addTab(tab: TerminalTab) {
        state.update { it.copy(tabs = it.tabs.open(tab), page = Page.TERMINAL) }
        tab.start(::onShellEnded)
    }

    private fun onShellEnded(tab: TerminalTab) {
        state.update { ui ->
            val index = ui.tabs.items.indexOf(tab)
            val tabs = ui.tabs.close(index)
            ui.copy(tabs = tabs, page = if (tabs.items.isEmpty() && ui.page == Page.TERMINAL) Page.PICKER else ui.page)
        }
        if (state.value.page == Page.PICKER) reloadContainers()
    }

    fun selectTab(index: Int) = state.update { it.copy(tabs = it.tabs.select(index), page = Page.TERMINAL) }

    fun selectNextTab() = state.update { it.copy(tabs = it.tabs.selectNext()) }

    fun selectPreviousTab() = state.update { it.copy(tabs = it.tabs.selectPrevious()) }

    fun closeTab(tab: TerminalTab) = tab.close()

    /** A new shell in the container of the tab in front, in the folder its shell reported (OSC 7), or the picker. */
    fun openNewTab() {
        val current = state.value.tabs.current ?: return show(Page.PICKER)
        if (current.container == ANDROID_SHELL) return openAndroidShell()
        openShell(current.container, current.isRoot, current.session.workingDirectory)
    }

    fun onTerminalSize(rows: Int, cols: Int) {
        lastSize = rows to cols
    }

    private fun sendResize(pty: FileDescriptor, rows: Int, cols: Int) {
        val copy = runCatching { Os.dup(pty) }.getOrNull() ?: return
        viewModelScope.launch(Dispatchers.IO) {
            DaemonConnection.withClient { it.resize(copy, rows, cols) }
            runCatching { Os.close(copy) }
        }
    }

    // ---- managing ------------------------------------------------------------------------

    fun start(name: String) = runOnContainer(name) { it.start(name, findDnsServers(getApplication()), findVpnNetwork(getApplication())) }

    fun stop(name: String) = runOnContainer(name) { it.stop(name) }

    fun delete(name: String) = runOnContainer(name) { client ->
        state.value.tabs.items.filter { it.container == name }.forEach(TerminalTab::close)
        client.delete(name)
    }

    fun rename(name: String, newName: String) = runOnContainer(name) { it.rename(name, newName) }

    fun setMicrophone(name: String, choice: MicrophoneChoice) = runOnContainer(name) { it.setContainerOptions(name, microphone = choice) }

    fun setSystemd(name: String, isOn: Boolean) = runOnContainer(name) { it.setContainerOptions(name, isSystemd = isOn) }

    fun setDeviceClass(name: String, deviceClass: String, isOn: Boolean) =
        runOnContainer(name) { it.setDeviceClass(name, deviceClass, isOn) }

    /** A new update check of a running container; the Manage page shows its progress and result. */
    fun checkUpdates(name: String) = runOnContainer(name) { it.updates(name, check = true) }

    /** Upgrades the container's packages and Flatpak apps in the background; a notification tells the end. */
    fun upgradeContainer(name: String) {
        viewModelScope.launch(Dispatchers.IO) {
            withBusy(name) {
                val result = LinuxUpdates.startUpgrade(getApplication(), name, isTellingFailure = false)
                if (result is DaemonResult.Failed) state.update { it.copy(error = result.error) }
                readUpdates()
                reloadContainers()
            }
        }
    }

    private fun <T> runOnContainer(name: String, action: (ContainerClient<FileDescriptor>) -> DaemonResult<T>) {
        viewModelScope.launch(Dispatchers.IO) {
            withBusy(name) {
                val result = DaemonConnection.withClient(action)
                if (result is DaemonResult.Failed) state.update { it.copy(error = result.error) }
                reloadContainers()
            }
        }
    }

    private inline fun withBusy(name: String, block: () -> Unit) {
        state.update { it.copy(busy = it.busy + name) }
        try {
            block()
        } finally {
            state.update { it.copy(busy = it.busy - name) }
        }
    }

    // ---- resources -----------------------------------------------------------------------

    private fun watchUsage() {
        if (usageJob?.isActive == true) return
        usageJob = viewModelScope.launch(Dispatchers.IO) {
            while (isActive) {
                readUsage()
                delay(USAGE_EVERY_MS)
            }
        }
    }

    private fun stopUsage() {
        usageJob?.cancel()
        usageJob = null
        cpuReadings.clear()
    }

    private fun readUsage() {
        val usage = state.value.containers.associate { c ->
            val stats = DaemonConnection.withClient { it.stats(c.name) }.valueOrNull()
            val now = System.currentTimeMillis()
            val reading = stats?.cpuUsec?.let { CpuReading(it, now) }
            val percent = reading?.let { Formats.findCpuPercent(cpuReadings[c.name], it) }
            reading?.let { cpuReadings[c.name] = it }
            c.name to Usage(stats?.memoryBytes, percent, stats?.pids, stats?.diskBytes)
        }
        state.update { it.copy(usage = usage) }
        readUpdates()
    }

    private fun readUpdates() {
        val updates = state.value.containers.mapNotNull { c -> DaemonConnection.withClient { it.updates(c.name) }.valueOrNull()?.let { c.name to it } }.toMap()
        state.update { it.copy(updates = updates) }
    }

    // ---- USB devices and drives ----------------------------------------------------------

    fun showDevices() = show(Page.DEVICES)

    private fun watchDevices() {
        if (devicesJob?.isActive == true) return
        devicesJob = viewModelScope.launch(Dispatchers.IO) {
            while (isActive) {
                readDevices()
                delay(DEVICES_EVERY_MS)
            }
        }
    }

    private fun stopDevices() {
        devicesJob?.cancel()
        devicesJob = null
    }

    private fun readDevices() {
        val devices = DaemonConnection.withClient { it.usbDevices() }.valueOrNull()
        val disks = DaemonConnection.withClient { it.usbDisks() }.valueOrNull()
        val features = DaemonConnection.withClient { it.features() }.valueOrNull()
        state.update { it.copy(usbDevices = devices ?: it.usbDevices, usbDisks = disks ?: it.usbDisks, features = features ?: it.features) }
    }

    /** One switch of the Devices or Settings page; the network follows the VPN switch at once. */
    fun setFeatures(update: FeaturesUpdate) {
        if (update.isScreenReader != null) ScreenReaderFollower.markChosen(getApplication())
        viewModelScope.launch(Dispatchers.IO) {
            val result = DaemonConnection.withClient { it.features(update) }
            result.valueOrNull()?.let { features -> state.update { it.copy(features = features) } }
            if (update.isVpnFollowed != null) {
                DaemonConnection.withClient { it.network(findDnsServers(getApplication()), findVpnNetwork(getApplication())) }
            }
            if (update.antigravity != null) {
                AntigravityProvider.notifyChange(getApplication())
            }
        }
    }

    // ---- backup and restore --------------------------------------------------------------

    /** The stopped container into the document [target] the person made (a folder of their choice). */
    fun exportContainer(name: String, target: Uri) = runBackup(BackupState(name, isExport = true), target) { client, fd, onProgress ->
        client.exportContainer(name, fd, onProgress)
    }

    /** A container from the archive [source], named [name]. */
    fun importContainer(source: Uri, name: String) = runBackup(BackupState(name, isExport = false), source) { client, fd, onProgress ->
        client.importContainer(fd, name, onProgress)
    }

    fun cancelBackup() {
        backupClient?.cancel()
    }

    private fun <T> runBackup(
        start: BackupState,
        uri: Uri,
        action: (ContainerClient<FileDescriptor>, FileDescriptor, (Long, Long) -> Unit) -> DaemonResult<T>,
    ) {
        if (state.value.backup != null) return
        state.update { it.copy(backup = start) }
        viewModelScope.launch(Dispatchers.IO) {
            val mode = if (start.isExport) "w" else "r"
            val file = runCatching { getApplication<Application>().contentResolver.openFileDescriptor(uri, mode) }.getOrNull()
            val result = file?.use { opened -> runBackupAction(opened, action) }
            val failure = (result as? DaemonResult.Failed<*>)?.error ?: if (file == null) ContainerError.IO else null
            if (failure != null && start.isExport) runCatching { DocumentsContract.deleteDocument(getApplication<Application>().contentResolver, uri) }
            backupClient = null
            state.update { it.copy(backup = null, error = failure?.takeIf { e -> e != ContainerError.CANCELLED }) }
            reloadContainers()
        }
    }

    private fun <T> runBackupAction(
        file: ParcelFileDescriptor,
        action: (ContainerClient<FileDescriptor>, FileDescriptor, (Long, Long) -> Unit) -> DaemonResult<T>,
    ): DaemonResult<T> = DaemonConnection.withClient { client ->
        backupClient = client
        action(client, file.fileDescriptor) { bytes, files -> state.update { it.copy(backup = it.backup?.copy(bytes = bytes, files = files)) } }
    }

    fun shareUsbDevice(container: String, device: UsbDevice) =
        runDeviceAction(container) { client -> startThen(client, container) { client.shareUsbDevice(container, device) } }

    fun unshareUsbDevice(container: String, device: UsbDevice) =
        runDeviceAction(container) { client -> client.unshareUsbDevice(container, device) }

    /** Android lets go of the drive, then the container gets the whole disk; the drive comes back if that fails. */
    fun giveDisk(container: String, disk: UsbDisk) = runDeviceAction(container) { client ->
        startThen(client, container) {
            if (!handoff.release(disk.name)) {
                handoff.giveBack(disk.name)
                DaemonResult.Failed(ContainerError.UNMOUNT_FAILED)
            } else {
                client.shareDisk(container, disk.name).also { result ->
                    if (result is DaemonResult.Ok) handoff.confirm(disk.name) else handoff.giveBack(disk.name)
                    DiskReturnService.start(getApplication())
                }
            }
        }
    }

    fun takeDisk(container: String, disk: UsbDisk) = runDeviceAction(container) { client ->
        client.unshareDisk(container, disk.name).also { if (it is DaemonResult.Ok) handoff.giveBack(disk.name) }
    }

    /** Sharing needs a running container: a stopped one starts first, with the network's name servers. */
    private fun startThen(client: ContainerClient<FileDescriptor>, container: String, action: () -> DaemonResult<Unit>): DaemonResult<Unit> {
        val started = client.start(container, findDnsServers(getApplication()), findVpnNetwork(getApplication()))
        return if (started is DaemonResult.Failed) DaemonResult.Failed(started.error) else action()
    }

    private fun runDeviceAction(container: String, action: (ContainerClient<FileDescriptor>) -> DaemonResult<Unit>) {
        viewModelScope.launch(Dispatchers.IO) {
            withBusy(container) {
                val result = DaemonConnection.withClient(action)
                if (result is DaemonResult.Failed) state.update { it.copy(error = result.error) }
                readDevices()
                reloadContainers()
            }
        }
    }

    // ---- install -------------------------------------------------------------------------

    fun suggestName(image: DistroImage): String = Names.suggestContainerName(image.distro, state.value.containers.map { it.name }.toSet())

    fun isNameTaken(name: String) = state.value.containers.any { it.name == name }

    fun install(image: DistroImage, name: String, isOwnHome: Boolean = false) {
        state.update { it.copy(install = InstallState.Running(name, null)) }
        viewModelScope.launch(Dispatchers.IO) {
            // Before the container exists, so its first start already installs the screen reader.
            followAndroidScreenReader()
            val outcome = installer.install(image, name, userName, isOwnHome) { step ->
                state.update { it.copy(install = InstallState.Running(name, step)) }
            }
            when (outcome) {
                is InstallOutcome.Done -> finishInstall(outcome.container.name)
                is InstallOutcome.Failed -> state.update { it.copy(install = InstallState.Failed(outcome.failure)) }
            }
        }
    }

    /**
     * The container exists: sound and graphics go in, as a step of the install. When that fails the container is
     * still made and works and its shell opens; the daemon retries at its next starts, and the person is told.
     */
    private fun finishInstall(name: String) {
        state.update { it.copy(install = InstallState.Running(name, InstallStep.Provisioning)) }
        val result = provisionNow(name)
        state.update { it.copy(install = null) }
        reloadContainers()
        // A normal creation: the shell opens, and the note is a dialog over it (TerminalPage shows the error).
        if (result is DaemonResult.Failed) state.update { it.copy(error = result.error.toProvisionError()) }
        openShell(name, asRoot = false)
    }

    private fun provisionNow(name: String): DaemonResult<Unit> {
        val dns = findDnsServers(getApplication())
        val vpn = findVpnNetwork(getApplication())
        return DaemonConnection.withClient { it.provision(name, dns, vpn) }
    }

    /** "Install sound and graphics" of a container made before they were part of the install (README, "Sound and graphics"). */
    fun provision(name: String) {
        viewModelScope.launch(Dispatchers.IO) {
            withBusy(name) {
                val result = provisionNow(name)
                if (result is DaemonResult.Failed) state.update { it.copy(error = result.error.toProvisionError()) }
                reloadContainers()
            }
        }
    }

    fun onInstallFailureShown() = state.update { it.copy(install = null) }

    /** TalkBack is on: the Linux apps get a screen reader too, unless the person already set that switch. */
    private fun followAndroidScreenReader() {
        ScreenReaderFollower.follow(getApplication())?.let { features -> state.update { it.copy(features = features) } }
    }

    fun isRunning(name: String) = state.value.containers.any { it.name == name && it.state == ContainerState.RUNNING }

    override fun onCleared() {
        state.value.tabs.items.forEach(TerminalTab::close)
    }

    private companion object {
        val PAGE_OPENERS: Map<Page, (TerminalViewModel) -> Unit> = mapOf(Page.INSTALL to TerminalViewModel::showInstall)
        const val DEFAULT_ROWS = 24
        const val DEFAULT_COLS = 80
        const val USAGE_EVERY_MS = 2_000L
        const val DEVICES_EVERY_MS = 2_000L
    }
}

private const val COMPOSITOR_PACKAGE = "org.lineageos.pcwayland"
private const val COMPOSITOR_SERVICE = "org.lineageos.pcwayland.CompositorService"
private const val SETTINGS_PREFS = "settings"
private const val KEY_SHIFT_ARROWS_SWITCH_TABS = "shift_arrows_switch_tabs"
private const val KEY_CLIPBOARD_READ = "osc52_read"
