package org.lineageos.pcterminal.store

import android.app.Application
import android.util.Log
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import org.lineageos.pcterminal.DaemonConnection
import org.lineageos.pcterminal.R
import org.lineageos.pcterminal.core.Container
import org.lineageos.pcterminal.core.DaemonResult
import org.lineageos.pcterminal.core.UpdateStatus
import org.lineageos.pcterminal.core.flatpak.AppUpdate
import org.lineageos.pcterminal.core.flatpak.DistroApp
import org.lineageos.pcterminal.core.flatpak.DistroDetails
import org.lineageos.pcterminal.core.flatpak.DistroInfo
import org.lineageos.pcterminal.core.flatpak.DistroProgress
import org.lineageos.pcterminal.core.flatpak.DistroScripts
import org.lineageos.pcterminal.core.flatpak.FlatpakProgress
import org.lineageos.pcterminal.core.flatpak.FlatpakScripts
import org.lineageos.pcterminal.core.flatpak.FlatpakTask
import org.lineageos.pcterminal.core.flatpak.InstalledApp
import org.lineageos.pcterminal.core.flatpak.InstalledPackage
import org.lineageos.pcterminal.core.flatpak.Installation
import org.lineageos.pcterminal.core.flatpak.PackageManager
import org.lineageos.pcterminal.core.flatpak.StoreApp
import org.lineageos.pcterminal.core.flatpak.StoreDetails
import org.lineageos.pcterminal.core.flatpak.StoreErrors
import org.lineageos.pcterminal.core.flatpak.StoreSize
import org.lineageos.pcterminal.core.valueOrNull
import org.lineageos.pcterminal.findDnsServers
import org.lineageos.pcterminal.findVpnNetwork

/** The rail: Explore, and Installed with the updates on top. */
enum class StoreTab { DISCOVER, INSTALLED }

/** Where an app comes from: Flathub (flatpak) or the container's distro (its package manager). */
enum class AppSource { FLATHUB, DISTRO }

/** The top bar's source filter: both sources, or one. */
enum class SourceFilter(val source: AppSource?) {
    ALL(null),
    FLATHUB(AppSource.FLATHUB),
    DISTRO(AppSource.DISTRO),
}

/** Whether the chosen container can take apps from Flathub yet. */
sealed interface Setup {
    data object Checking : Setup
    data object Ready : Setup
    data object NoDaemon : Setup
    data object NoContainers : Setup
    data class FlatpakMissing(val canInstall: Boolean) : Setup
    data object Failed : Setup
}

/** The container's distro as the second source: being read, known, or none the store can use. */
sealed interface DistroState {
    data object Checking : DistroState
    data class Ready(val info: DistroInfo) : DistroState
    data object None : DistroState
}

sealed interface Feed {
    data object Loading : Feed
    data class Loaded(val apps: List<StoreApp>, val page: Int, val hasMore: Boolean, val isLoadingMore: Boolean = false) : Feed
    data object Failed : Feed
}

/** A shelf of Explore's home (and the featured apps): the first page of one of Flathub's lists. */
sealed interface Shelf {
    data object Loading : Shelf
    data class Loaded(val apps: List<StoreApp>) : Shelf
    data object Failed : Shelf
}

sealed interface DistroSearch {
    data object Loading : DistroSearch
    data class Loaded(val apps: List<DistroApp>) : DistroSearch
    data object Failed : DistroSearch
}

/** An app as a card or a row knows it: its Flathub id, its distro package, or both, and what to show meanwhile. */
data class AppRef(
    val flathubId: String?,
    val packageName: String?,
    val name: String,
    val summary: String = "",
    val iconUrl: String? = null,
    val isVerified: Boolean = false,
) {
    /** One key per app, for lists and for the task that runs on it. */
    val key: String get() = flathubId?.let { "fh:$it" } ?: "pkg:$packageName"
}

/** An app's page: Flathub's data and the distro package's, each loaded on its own, and the source the person picked. */
data class DetailsState(
    val ref: AppRef,
    val source: AppSource,
    val details: StoreDetails? = null,
    val size: StoreSize? = null,
    val isFlathubFailed: Boolean = false,
    val packageName: String? = ref.packageName,
    val distroDetails: DistroDetails? = null,
    val isDistroLoading: Boolean = false,
)

/** What a running task does, for its button and its messages. */
enum class TaskKind(val doneText: Int, val failedText: Int) {
    SETUP(R.string.store_setup_done, R.string.store_setup_failed),
    INSTALL(R.string.store_install_done, R.string.store_install_failed),
    UPDATE(R.string.store_update_done, R.string.store_update_failed),
    UPDATE_ALL(R.string.store_update_all_done, R.string.store_update_failed),
    SYSTEM_UPDATE(R.string.store_system_update_done, R.string.store_update_failed),
    REMOVE(R.string.store_remove_done, R.string.store_remove_failed),
    OPEN(R.string.store_open_done, R.string.store_open_failed),
}

/** [key] is the app's [AppRef.key], null for tasks of the whole container (setup, update all). */
data class StoreTask(val kind: TaskKind, val key: String?, val name: String, val progress: Float? = null, val canCancel: Boolean = false)

/** A one-time message: a string with the app's name in it, and for a failed task the end of what it printed. */
data class StoreMessage(val text: Int, val name: String, val details: String? = null)

data class StoreUi(
    val tab: StoreTab = StoreTab.DISCOVER,
    val containers: List<Container> = emptyList(),
    val container: String? = null,
    val setup: Setup = Setup.Checking,
    val distro: DistroState = DistroState.Checking,
    val filter: SourceFilter = SourceFilter.ALL,
    /** The search box: a search on Explore, a filter on Installed. */
    val query: String = "",
    /** null: Explore's home; else a whole list (See all, a category) or a search. */
    val browse: FeedSource? = null,
    val feed: Feed = Feed.Loading,
    val distroSearch: DistroSearch? = null,
    val shelves: Map<FeedSource, Shelf> = emptyMap(),
    /** Flathub ids the distro has too (AppStream), with their package. */
    val distroIds: Map<String, String> = emptyMap(),
    /** null while it is read. */
    val installed: List<InstalledApp>? = null,
    val distroInstalled: List<InstalledPackage>? = null,
    val updates: List<AppUpdate>? = null,
    /** The daemon's last check of the distro's packages (README, "Updates"). */
    val systemUpdates: UpdateStatus? = null,
    val isCheckingUpdates: Boolean = false,
    val details: DetailsState? = null,
    val task: StoreTask? = null,
    val message: StoreMessage? = null,
    val isNotifyingUpdates: Boolean = false,
) {
    val installedIds: Map<String, InstalledApp> get() = installed.orEmpty().associateBy { it.appId }
    val updateIds: Map<String, AppUpdate> get() = updates.orEmpty().associateBy { it.appId }
    val distroInfo: DistroInfo? get() = (distro as? DistroState.Ready)?.info
    val distroPackages: Map<String, InstalledPackage> get() = distroInstalled.orEmpty().associateBy { it.packageName }
    val systemPackageCount: Long get() = systemUpdates?.packageCount ?: 0

    /** The rail's badge: each Flathub app with an update, and the distro's packages as one. */
    val updateCount: Int get() = updates.orEmpty().size + (1.takeIf { systemPackageCount > 0 } ?: 0)

    /** Whether the filter lets [source] show; the distro only when the container has one the store knows. */
    fun shows(source: AppSource): Boolean = (filter.source ?: source) == source && (source == AppSource.FLATHUB || distroInfo != null)
}

/** The store's window: Flathub's catalog and the container's distro repositories, flatpak and the package manager. */
class StoreViewModel(application: Application) : AndroidViewModel(application) {
    private val prefs = StorePrefs(application)
    private val runner = FlatpakRunner(application)
    private val state = MutableStateFlow(StoreUi(isNotifyingUpdates = prefs.isNotifyingUpdates))
    val ui: StateFlow<StoreUi> = state
    private var feedJob: Job? = null
    private val lookupLock = Mutex()
    private val lookedUp = mutableSetOf<String>()

    private val flatpakWatch = TaskWatch(isCancellable = true, parse = { FlatpakProgress.parse(it) }, isCommitted = { false })

    @Volatile
    private var control: TaskControl? = null

    @Volatile
    private var isCancelled = false

    init {
        viewModelScope.launch(Dispatchers.IO) { findContainers() }
    }

    // ---- containers --------------------------------------------------------------------------

    // The choice is read after the list came back: the person (or the notification) may have picked one meanwhile.
    private fun findContainers() {
        val containers = DaemonConnection.withClient { it.list() }.valueOrNull()
            ?: return state.update { it.copy(setup = Setup.NoDaemon, distro = DistroState.None) }
        val wanted = prefs.container
        val chosen = containers.firstOrNull { it.name == wanted } ?: containers.firstOrNull()
        state.update { it.copy(containers = containers, container = chosen?.name) }
        if (chosen == null) return state.update { it.copy(setup = Setup.NoContainers, distro = DistroState.None) }
        viewModelScope.launch(Dispatchers.IO) { checkDistro(chosen) }
        checkFlatpak(chosen)
    }

    fun selectContainer(name: String) {
        if (state.value.task != null) return
        prefs.container = name
        synchronized(lookedUp) { lookedUp.clear() }
        state.update {
            it.copy(
                container = name, setup = Setup.Checking, distro = DistroState.Checking, installed = null, distroInstalled = null,
                updates = null, systemUpdates = null, distroIds = emptyMap(), distroSearch = null, details = null,
            )
        }
        viewModelScope.launch(Dispatchers.IO) { findContainers() }
    }

    /** Opened from the update notification: that container and the Installed page, where the updates are. */
    fun showFromNotification(container: String?, tab: StoreTab) {
        state.update { it.copy(tab = tab, details = null) }
        if (container != null && container != state.value.container) selectContainer(container)
    }

    private fun checkFlatpak(container: Container) {
        val result = runner.run(container.name, FlatpakScripts.detect()).valueOrNull()
        val setup = SETUP_BY_STATUS[result?.status]?.invoke(container) ?: Setup.Failed
        state.update { it.updateIf(it.container == container.name) { copy(setup = setup) } }
        if (setup == Setup.Ready && state.value.container == container.name) refreshInstalled(checkUpdates = true)
    }

    fun installFlatpak() {
        val container = currentContainer() ?: return
        val task = FlatpakScripts.installFlatpak(container.distro) ?: return
        runTask(StoreTask(TaskKind.SETUP, null, container.name), task, flatpakWatch) { isOk ->
            runner.takeIf { isOk }?.run(container.name, FlatpakScripts.addFlathub())
            checkFlatpak(container)
            isOk
        }
    }

    private fun currentContainer(): Container? = state.value.let { ui -> ui.containers.firstOrNull { it.name == ui.container } }

    /** The distro source: os-release and the tools, then its installed apps and the last update check. */
    private suspend fun checkDistro(container: Container) {
        val info = runner.run(container.name, DistroScripts.detect()).valueOrNull()?.output?.let(DistroScripts::parseInfo)
        val distro = info?.let { DistroState.Ready(it) } ?: DistroState.None
        state.update { it.updateIf(it.container == container.name) { copy(distro = distro, filter = filter.takeIf { info != null } ?: SourceFilter.ALL) } }
        if (info == null || state.value.container != container.name) return
        refreshDistroInstalled()
        readSystemUpdates(container.name)
        lookupShelves()
    }

    // ---- catalog -----------------------------------------------------------------------------

    fun selectTab(tab: StoreTab) {
        state.update { it.copy(tab = tab, details = null, query = "") }
        if (tab == StoreTab.INSTALLED && state.value.updates == null && state.value.setup == Setup.Ready) checkUpdates()
    }

    fun selectFilter(filter: SourceFilter) {
        state.update { ui -> ui.copy(filter = filter, browse = ui.browse.takeUnless { filter == SourceFilter.DISTRO && it !is FeedSource.Search }) }
        val browse = state.value.browse as? FeedSource.Search ?: return
        if (state.value.distroSearch == null) searchDistro(browse.query)
    }

    /** A whole list: See all on a shelf, or a category tile. */
    fun browse(source: FeedSource) {
        state.update { it.copy(browse = source, tab = StoreTab.DISCOVER, details = null, distroSearch = null) }
        loadFeed()
    }

    fun closeBrowse() = state.update { it.copy(browse = null, query = "", distroSearch = null) }

    /** Explore searches both sources; Installed only filters its lists. */
    fun search(query: String) {
        val text = query.trim()
        state.update { it.copy(query = text) }
        if (state.value.tab == StoreTab.INSTALLED) return
        if (text.isEmpty()) return closeBrowse()
        browse(FeedSource.Search(text))
        searchDistro(text)
    }

    fun retryFeed() = loadFeed()

    private fun loadFeed() {
        val source = state.value.browse ?: return
        feedJob?.cancel()
        state.update { it.copy(feed = Feed.Loading) }
        feedJob = viewModelScope.launch(Dispatchers.IO) {
            val feed = runCatching { FlathubClient.fetchPage(source, 1) }
                .map { Feed.Loaded(it.apps, it.page, it.hasMore) }.getOrDefault(Feed.Failed)
            state.update { it.updateIf(it.browse == source) { copy(feed = feed) } }
        }
    }

    fun loadMore() {
        val loaded = state.value.feed as? Feed.Loaded ?: return
        if (!loaded.hasMore || loaded.isLoadingMore) return
        val source = state.value.browse ?: return
        state.update { it.copy(feed = loaded.copy(isLoadingMore = true)) }
        viewModelScope.launch(Dispatchers.IO) {
            val next = runCatching { FlathubClient.fetchPage(source, loaded.page + 1) }.getOrNull()
            val feed = next?.let { page -> Feed.Loaded((loaded.apps + page.apps).distinctBy { it.appId }, page.page, page.hasMore) }
                ?: loaded.copy(isLoadingMore = false)
            state.update { it.updateIf(it.browse == source) { copy(feed = feed) } }
        }
    }

    /** A shelf, the first time it shows (or again after it failed); the distro's copies of its apps are looked up after. */
    fun loadShelf(source: FeedSource) {
        val current = state.value.shelves[source]
        if (current != null && current != Shelf.Failed) return
        state.update { it.copy(shelves = it.shelves + (source to Shelf.Loading)) }
        viewModelScope.launch(Dispatchers.IO) {
            val apps = runCatching { FlathubClient.fetchPage(source, 1).apps }.getOrNull()
            state.update { it.copy(shelves = it.shelves + (source to (apps?.let { list -> Shelf.Loaded(list) } ?: Shelf.Failed))) }
            apps?.let { list -> lookupDistro(list.take(LOOKUP_PER_SHELF).map { it.appId }) }
        }
    }

    private fun searchDistro(query: String) {
        val ui = state.value
        val info = ui.distroInfo?.takeIf { ui.shows(AppSource.DISTRO) } ?: return
        val container = ui.container ?: return
        state.update { it.copy(distroSearch = DistroSearch.Loading) }
        viewModelScope.launch(Dispatchers.IO) {
            val output = runner.run(container, DistroScripts.search(info.manager, query)).valueOrNull()
            val apps = output?.let { DistroScripts.parseSearch(info.manager, it.output, query) }
            val found = apps.orEmpty().mapNotNull { app -> app.flathubId?.let { it to app.packageName } }.toMap()
            state.update { now ->
                now.updateIf(now.browse == FeedSource.Search(query) && now.container == container) {
                    copy(distroSearch = apps?.let { DistroSearch.Loaded(it) } ?: DistroSearch.Failed, distroIds = distroIds + found)
                }
            }
        }
    }

    /** Which of these Flathub apps the distro has too, through AppStream; one lookup at a time, each id once. */
    private fun lookupDistro(ids: List<String>) {
        val ui = state.value
        val info = ui.distroInfo?.takeIf { it.hasAppStream } ?: return
        val container = ui.container ?: return
        val fresh = synchronized(lookedUp) { ids.filter { lookedUp.add(it) } }
        if (fresh.isEmpty()) return
        viewModelScope.launch(Dispatchers.IO) {
            val found = lookupLock.withLock { runner.run(container, DistroScripts.lookup(fresh)).valueOrNull() }
                ?.let { DistroScripts.parseLookup(it.output) }.orEmpty()
            state.update { it.updateIf(it.container == container && it.distroInfo == info) { copy(distroIds = distroIds + found) } }
        }
    }

    // Shelves loaded before the distro was known.
    private fun lookupShelves() = state.value.shelves.values.filterIsInstance<Shelf.Loaded>()
        .forEach { shelf -> lookupDistro(shelf.apps.take(LOOKUP_PER_SHELF).map { it.appId }) }

    // ---- an app's page -----------------------------------------------------------------------

    fun openDetails(ref: AppRef) {
        val ui = state.value
        val packageName = ref.packageName ?: ref.flathubId?.let(ui.distroIds::get)
        val details = DetailsState(ref.copy(packageName = packageName), pickSource(ui, ref.flathubId, packageName), packageName = packageName)
        state.update { it.copy(details = details) }
        ref.flathubId?.let { loadFlathubDetails(it) }
        packageName?.let { loadDistroDetails(ref, it) } ?: ref.flathubId?.let { findDistroPackage(ref, it) }
    }

    fun selectDetailsSource(source: AppSource) = state.update { ui -> ui.copy(details = ui.details?.copy(source = source)) }

    fun closeDetails() = state.update { it.copy(details = null) }

    private fun loadFlathubDetails(appId: String) = viewModelScope.launch(Dispatchers.IO) {
        val details = runCatching { FlathubClient.fetchDetails(appId) }.getOrNull()
        val size = details?.let { FlathubClient.fetchSize(appId) }
        updateDetails({ it.ref.flathubId == appId }) { copy(details = details, size = size, isFlathubFailed = details == null) }
    }

    private fun loadDistroDetails(ref: AppRef, packageName: String) {
        val ui = state.value
        val info = ui.distroInfo ?: return
        val container = ui.container ?: return
        updateDetails({ it.ref.key == ref.key }) { copy(packageName = packageName, isDistroLoading = true) }
        viewModelScope.launch(Dispatchers.IO) {
            val output = runner.run(container, DistroScripts.details(info.manager, packageName)).valueOrNull()
            val details = output?.takeIf { it.isOk }?.let { DistroScripts.parseDetails(info.manager, packageName, it.output) }
            updateDetails({ it.ref.key == ref.key }) {
                copy(distroDetails = details, isDistroLoading = false, packageName = packageName.takeIf { details != null })
            }
        }
    }

    /** A Flathub app opened before its lookup: AppStream is asked for this one now. */
    private fun findDistroPackage(ref: AppRef, appId: String) {
        val ui = state.value
        ui.distroInfo?.takeIf { it.hasAppStream } ?: return
        val container = ui.container ?: return
        updateDetails({ it.ref.key == ref.key }) { copy(isDistroLoading = true) }
        viewModelScope.launch(Dispatchers.IO) {
            val found = lookupLock.withLock { runner.run(container, DistroScripts.lookup(listOf(appId))).valueOrNull() }
                ?.let { DistroScripts.parseLookup(it.output) }.orEmpty()
            state.update { it.copy(distroIds = it.distroIds + found) }
            updateDetails({ it.ref.key == ref.key }) { copy(isDistroLoading = false) }
            found[appId]?.let { loadDistroDetails(ref, it) }
        }
    }

    private fun updateDetails(isSame: (DetailsState) -> Boolean, change: DetailsState.() -> DetailsState) = state.update { ui ->
        ui.details?.takeIf(isSame)?.let { ui.copy(details = it.change()) } ?: ui
    }

    // ---- tasks -------------------------------------------------------------------------------

    fun install(ref: AppRef, source: AppSource) = INSTALLS.getValue(source)(this, ref)

    fun remove(ref: AppRef, source: AppSource) = REMOVES.getValue(source)(this, ref)

    fun open(ref: AppRef, source: AppSource) = OPENS.getValue(source)(this, ref)

    fun update(ref: AppRef, installation: Installation) {
        val appId = ref.flathubId ?: return
        runAppTask(TaskKind.UPDATE, ref, FlatpakScripts.update(appId, installation), flatpakWatch, AppSource.FLATHUB)
    }

    private fun installFromFlathub(ref: AppRef) {
        val appId = ref.flathubId ?: return
        runAppTask(TaskKind.INSTALL, ref, FlatpakScripts.install(appId), flatpakWatch, AppSource.FLATHUB)
    }

    private fun removeFromFlathub(ref: AppRef) {
        val app = ref.flathubId?.let(state.value.installedIds::get) ?: return
        runAppTask(TaskKind.REMOVE, ref, FlatpakScripts.uninstall(app.appId, app.installation), fixedWatch(flatpakWatch), AppSource.FLATHUB)
    }

    private fun openFromFlathub(ref: AppRef) {
        val appId = ref.flathubId ?: return
        runAppTask(TaskKind.OPEN, ref, FlatpakScripts.open(appId), fixedWatch(flatpakWatch), AppSource.FLATHUB, isQuiet = true)
    }

    private fun installFromDistro(ref: AppRef) {
        val manager = state.value.distroInfo?.manager ?: return
        val packageName = ref.packageName ?: return
        runAppTask(TaskKind.INSTALL, ref, DistroScripts.install(manager, packageName), distroWatch(manager), AppSource.DISTRO)
    }

    private fun removeFromDistro(ref: AppRef) {
        val manager = state.value.distroInfo?.manager ?: return
        val packageName = ref.packageName ?: return
        runAppTask(TaskKind.REMOVE, ref, DistroScripts.remove(manager, packageName), fixedWatch(distroWatch(manager)), AppSource.DISTRO)
    }

    private fun openFromDistro(ref: AppRef) {
        val desktopFile = ref.packageName?.let(state.value.distroPackages::get)?.desktopFile ?: return
        runAppTask(TaskKind.OPEN, ref, DistroScripts.open(desktopFile), fixedWatch(flatpakWatch), AppSource.DISTRO, isQuiet = true)
    }

    /**
     * With distro packages waiting, the daemon's upgrade (it also updates both Flatpak installations); else Flatpak's
     * update of the person's installation, then the system one when it has updates too (as root).
     */
    fun updateAll() {
        if (state.value.systemPackageCount > 0) return updateSystem()
        val installations = state.value.updates.orEmpty().map { it.installation }.toSet().ifEmpty { setOf(Installation.USER) }
        val container = state.value.container ?: return
        val tasks = Installation.entries.filter { it in installations }.map(FlatpakScripts::updateAll)
        runTask(StoreTask(TaskKind.UPDATE_ALL, null, container, canCancel = true), tasks.first(), flatpakWatch) { isOk ->
            val isAllOk = isOk && tasks.drop(1).all { runner.run(container, it).valueOrNull()?.isOk == true }
            refreshInstalled(checkUpdates = true)
            isAllOk
        }
    }

    /** The distro's packages and both Flatpak installations, by pc-containerd's `upgrade`; it cannot be stopped. */
    fun updateSystem() {
        val container = state.value.container ?: return
        if (state.value.task != null) return
        state.update { it.copy(task = StoreTask(TaskKind.SYSTEM_UPDATE, null, container)) }
        viewModelScope.launch(Dispatchers.IO) {
            val isOk = upgradeSystem(container)
            state.update { it.copy(task = null, message = StoreMessage(TaskKind.SYSTEM_UPDATE.doneText.takeIf { isOk } ?: TaskKind.SYSTEM_UPDATE.failedText, container)) }
            refreshDistroInstalled()
            refreshInstalled(checkUpdates = true)
        }
    }

    /** Stops the running task while its tool still allows it (Flatpak always, a package manager until it changes the system). */
    fun cancelTask() {
        if (state.value.task?.canCancel != true) return
        isCancelled = true
        control?.interrupt()
    }

    private fun runAppTask(kind: TaskKind, ref: AppRef, task: FlatpakTask, watch: TaskWatch, source: AppSource, isQuiet: Boolean = false) =
        runTask(StoreTask(kind, ref.key, ref.name, canCancel = watch.isCancellable), task, watch, isQuiet) { isOk ->
            if (kind != TaskKind.OPEN) REFRESHES.getValue(source)(this, kind)
            isOk
        }

    /**
     * Runs one task at a time in the chosen container, its progress read from the output; [after] runs on the same
     * thread with whether it worked and gives the final answer (a later step can still fail). Once [TaskWatch.isCommitted]
     * says the tool began changing the system, Stop goes away for good.
     */
    private fun runTask(task: StoreTask, script: FlatpakTask, watch: TaskWatch, isQuiet: Boolean = false, after: (Boolean) -> Boolean = { it }) {
        val container = state.value.container ?: return
        if (state.value.task != null) return
        isCancelled = false
        state.update { it.copy(task = task) }
        viewModelScope.launch(Dispatchers.IO) {
            val result = runner.run(container, script, onStarted = { control = it }) { output ->
                val progress = watch.parse(output)
                val isCommitted = watch.isCommitted(output)
                state.update { ui ->
                    ui.copy(task = ui.task?.let { running -> running.copy(progress = progress ?: running.progress, canCancel = running.canCancel && !isCommitted) })
                }
            }
            control = null
            val isOk = (result as? DaemonResult.Ok)?.value?.isOk == true
            val isDone = after(isOk)
            val text = task.kind.doneText.takeIf { isDone } ?: R.string.store_task_cancelled.takeIf { isCancelled } ?: task.kind.failedText
            val details = describeFailure(result)
            state.update { it.copy(task = null, message = StoreMessage(text, task.name, details).takeUnless { isQuiet && isDone }) }
            details?.let { reportFailure(container, task, result, it) }
        }
    }

    /** The end of what the script printed when it failed (or why it never ran); null when it worked or was stopped. */
    private fun describeFailure(result: DaemonResult<TaskOutput>): String? {
        if (isCancelled) return null
        val output = (result as? DaemonResult.Ok)?.value ?: return describeStatus(result)
        if (output.isOk) return null
        return StoreErrors.cleanTail(output.output).ifEmpty { describeStatus(result) }
    }

    private fun describeStatus(result: DaemonResult<TaskOutput>): String =
        (result as? DaemonResult.Ok)?.value?.status?.let { "exit status $it" }
            ?: (result as? DaemonResult.Failed)?.let { "pc-containerd: ${it.error.code}" }
            ?: "stopped before its end"

    /**
     * Into the log and the container's [StoreErrors.LOG], which Diagnostics collects, so a report carries the real
     * error (#735). logd cuts long entries, so the text goes in pieces.
     */
    private fun reportFailure(container: String, task: StoreTask, result: DaemonResult<TaskOutput>, details: String) {
        val title = "${task.kind.name.lowercase()} ${task.name} failed (${describeStatus(result)})"
        Log.w(TAG, "$title in $container")
        details.chunked(LOG_CHUNK).forEach { Log.w(TAG, it) }
        runner.run(container, StoreErrors.save(title, details))
    }

    fun refreshInstalled(checkUpdates: Boolean = false) {
        val container = state.value.container ?: return
        if (state.value.setup != Setup.Ready) return
        viewModelScope.launch(Dispatchers.IO) {
            val output = runner.run(container, FlatpakScripts.list()).valueOrNull()
            val installed = output?.takeIf { it.isOk }?.let { FlatpakScripts.parseInstalled(it.output) }
            state.update { it.updateIf(it.container == container) { copy(installed = installed ?: this.installed ?: emptyList()) } }
            if (checkUpdates) checkUpdates()
        }
    }

    fun refreshDistroInstalled() {
        val container = state.value.container ?: return
        val info = state.value.distroInfo ?: return
        viewModelScope.launch(Dispatchers.IO) {
            val output = runner.run(container, DistroScripts.installed(info.manager)).valueOrNull()
            val installed = output?.takeIf { it.isOk }?.let { DistroScripts.parseInstalled(it.output) }
            state.update { it.updateIf(it.container == container) { copy(distroInstalled = installed ?: distroInstalled ?: emptyList()) } }
        }
    }

    /** Flatpak's updates of both installations and, with a distro, a new check of its packages by the daemon. */
    fun checkUpdates() {
        val container = state.value.container ?: return
        if (state.value.isCheckingUpdates) return
        state.update { it.copy(isCheckingUpdates = true) }
        viewModelScope.launch(Dispatchers.IO) {
            val output = runner.takeIf { state.value.setup == Setup.Ready }?.run(container, FlatpakScripts.updates())?.valueOrNull()
            val updates = output?.takeIf { it.isOk }?.let { FlatpakScripts.parseUpdates(it.output) }
            val system = state.value.distroInfo?.let { checkSystem(container) }
            state.update { ui ->
                ui.updateIf(ui.container == container) {
                    copy(updates = updates ?: this.updates, systemUpdates = system ?: systemUpdates)
                }.copy(isCheckingUpdates = false)
            }
        }
    }

    // ---- the distro's packages, through the daemon's updates and upgrade -------------------------

    /** The last check; a new one when there was none or it is older than a day. */
    private suspend fun readSystemUpdates(container: String) {
        val status = DaemonConnection.withClient { it.updates(container) }.valueOrNull() ?: return
        state.update { it.updateIf(it.container == container) { copy(systemUpdates = status) } }
        val age = nowSeconds() - (status.checked ?: 0)
        if (age < DAY_SECONDS || status.isBusy) return
        val checked = checkSystem(container) ?: return
        state.update { it.updateIf(it.container == container) { copy(systemUpdates = checked) } }
    }

    private suspend fun checkSystem(container: String): UpdateStatus? {
        val asked = nowSeconds()
        DaemonConnection.withClient { it.updates(container, check = true) }.valueOrNull() ?: return null
        return waitForUpdates(container, CHECK_WAIT_MS) { isFinishedSince(it, asked) }
    }

    /** Waits for a running check first: the daemon runs one script at a time and would skip the upgrade. */
    private suspend fun upgradeSystem(container: String): Boolean {
        waitForUpdates(container, CHECK_WAIT_MS) { !it.isBusy }
        val asked = nowSeconds()
        val app = getApplication<Application>()
        val started = DaemonConnection.withClient { client ->
            val start = client.start(container, findDnsServers(app), findVpnNetwork(app))
            start.takeIf { it is DaemonResult.Failed } ?: client.upgrade(container)
        }
        if (started is DaemonResult.Failed) return false
        val end = waitForUpdates(container, UPGRADE_WAIT_MS) { isFinishedSince(it, asked) } ?: return false
        state.update { it.updateIf(it.container == container) { copy(systemUpdates = end) } }
        return (end.checked ?: 0) >= asked && !end.isFailed
    }

    // A script writes its result with the time it ended; a stopped container ends the wait too.
    private fun isFinishedSince(status: UpdateStatus, asked: Long): Boolean =
        !status.isBusy && ((status.checked ?: 0) >= asked || status.state == UpdateStatus.STATE_STOPPED)

    /** Reads `updates` every few seconds until [isOver], the daemon is gone or [timeoutMs] passed: the last status. */
    private suspend fun waitForUpdates(container: String, timeoutMs: Long, isOver: (UpdateStatus) -> Boolean): UpdateStatus? {
        val end = System.currentTimeMillis() + timeoutMs
        while (System.currentTimeMillis() < end) {
            val status = DaemonConnection.withClient { it.updates(container) }.valueOrNull() ?: return null
            if (isOver(status)) return status
            delay(POLL_MS)
        }
        return null
    }

    private fun nowSeconds(): Long = System.currentTimeMillis() / 1000

    // ---- settings and messages ----------------------------------------------------------------

    fun setNotifyingUpdates(isOn: Boolean) {
        prefs.isNotifyingUpdates = isOn
        UpdateCheck.schedule(getApplication<Application>(), isOn)
        state.update { it.copy(isNotifyingUpdates = isOn) }
    }

    fun onMessageShown() = state.update { it.copy(message = null) }

    /** [change] applied only when the reply is still for what the window shows (the person may have moved on). */
    private fun StoreUi.updateIf(isSame: Boolean, change: StoreUi.() -> StoreUi): StoreUi = takeUnless { isSame } ?: change()

    /** Which app source a page opens on: the one it is installed from, else the filter's, else Flathub when it has it. */
    private fun pickSource(ui: StoreUi, flathubId: String?, packageName: String?): AppSource {
        val isFromFlathub = flathubId != null && flathubId in ui.installedIds
        val isFromDistro = packageName != null && packageName in ui.distroPackages
        return AppSource.FLATHUB.takeIf { isFromFlathub } ?: AppSource.DISTRO.takeIf { isFromDistro }
            ?: ui.filter.source?.takeIf { (it == AppSource.FLATHUB && flathubId != null) || (it == AppSource.DISTRO && packageName != null) }
            ?: AppSource.FLATHUB.takeIf { flathubId != null } ?: AppSource.DISTRO
    }

    private fun distroWatch(manager: PackageManager) = TaskWatch(
        isCancellable = true,
        parse = { DistroProgress.parse(manager, it) },
        isCommitted = { DistroProgress.isCommitted(manager, it) },
    )

    /** The same progress, never stopped: removals and opening. */
    private fun fixedWatch(watch: TaskWatch) = watch.copy(isCancellable = false)

    private companion object {
        /** The exit status of [FlatpakScripts.detect]: there, missing (installable or not). */
        val SETUP_BY_STATUS: Map<Int?, (Container) -> Setup> = mapOf(
            0 to { _ -> Setup.Ready },
            FlatpakScripts.MISSING to { container -> Setup.FlatpakMissing(FlatpakScripts.canInstallFlatpak(container.distro)) },
        )

        val INSTALLS: Map<AppSource, (StoreViewModel, AppRef) -> Unit> = mapOf(
            AppSource.FLATHUB to { vm, ref -> vm.installFromFlathub(ref) },
            AppSource.DISTRO to { vm, ref -> vm.installFromDistro(ref) },
        )
        val REMOVES: Map<AppSource, (StoreViewModel, AppRef) -> Unit> = mapOf(
            AppSource.FLATHUB to { vm, ref -> vm.removeFromFlathub(ref) },
            AppSource.DISTRO to { vm, ref -> vm.removeFromDistro(ref) },
        )
        val OPENS: Map<AppSource, (StoreViewModel, AppRef) -> Unit> = mapOf(
            AppSource.FLATHUB to { vm, ref -> vm.openFromFlathub(ref) },
            AppSource.DISTRO to { vm, ref -> vm.openFromDistro(ref) },
        )

        /** After a change: the source's installed list, and Flatpak's updates unless it was an install. */
        val REFRESHES: Map<AppSource, (StoreViewModel, TaskKind) -> Unit> = mapOf(
            AppSource.FLATHUB to { vm, kind -> vm.refreshInstalled(checkUpdates = kind != TaskKind.INSTALL) },
            AppSource.DISTRO to { vm, _ -> vm.refreshDistroInstalled() },
        )

        const val TAG = "PcStore"
        const val LOG_CHUNK = 3000

        /** Each shelf's first apps are looked up in the distro: about what a shelf shows, and a few more. */
        const val LOOKUP_PER_SHELF = 12
        const val POLL_MS = 2_000L
        const val CHECK_WAIT_MS = 15 * 60 * 1000L
        const val UPGRADE_WAIT_MS = 2 * 60 * 60 * 1000L
        const val DAY_SECONDS = 24 * 60 * 60L
    }
}

/** How a task's output is read: its progress, and whether its tool began changing the system (no Stop from then on). */
internal data class TaskWatch(val isCancellable: Boolean, val parse: (String) -> Float?, val isCommitted: (String) -> Boolean)
