package org.lineageos.pcterminal.browser

import android.content.ActivityNotFoundException
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.util.Log
import android.widget.Toast
import java.io.FileDescriptor
import java.util.Locale
import org.lineageos.pcterminal.DaemonConnection
import org.lineageos.pcterminal.NetworkPolicyService
import org.lineageos.pcterminal.R
import org.lineageos.pcterminal.core.ContainerClient
import org.lineageos.pcterminal.core.ContainerError
import org.lineageos.pcterminal.core.ContainerState
import org.lineageos.pcterminal.core.DaemonResult
import org.lineageos.pcterminal.core.DesktopApp
import org.lineageos.pcterminal.core.LinkRoute
import org.lineageos.pcterminal.core.LinuxBrowser
import org.lineageos.pcterminal.core.valueOrNull
import org.lineageos.pcterminal.findDnsServers
import org.lineageos.pcterminal.findVpnNetwork

/**
 * Opens an Android app's link in the Linux browser (README, "Linux browser"): the browser chosen in Settings, or
 * xdg-open, runs in the chosen container with the link as its argument. A link that cannot open there opens in an
 * Android browser, never in this one again.
 */
object LinuxLinks {
    private const val TAG = "PcTerminal"

    /** A browser that cannot open (no display, a missing program) ends within this; one that opened keeps running. */
    private const val STATUS_WAIT_MS = 3_000L

    /** [caller] is the package that started the link's Activity, when Android says it. */
    fun open(context: Context, url: String, caller: String?) {
        when (LinuxBrowser.routeOf(url, caller)) {
            LinkRoute.LINUX -> Thread { openInLinux(context, url) }.start()
            LinkRoute.ANDROID -> openInAndroid(context, url)
            LinkRoute.REFUSED -> Log.w(TAG, "linux browser: refused a link that is not http or https")
        }
    }

    /** The browsers of [container], for the Settings page. Blocks: call it off the main thread. */
    fun findBrowsers(container: String): List<DesktopApp> =
        LinuxBrowser.browsersOf(DaemonConnection.withClient { it.apps(container, findLocale()) }.valueOrNull().orEmpty())

    private fun openInLinux(context: Context, url: String) {
        val result = isOpenedInLinux(context, url)
        if (result.valueOrNull() == true) return
        Log.w(TAG, "linux browser: the link did not open in Linux: $result")
        context.mainExecutor.execute {
            Toast.makeText(context, R.string.linux_browser_failed, Toast.LENGTH_LONG).show()
            openInAndroid(context, url)
        }
    }

    // The daemon keeps the launch's connection until the browser ends (120 s at most): its end is asked on another one,
    // which waits STATUS_WAIT_MS. A daemon that does not follow launches, or a status that cannot be read, counts as
    // opened: the link opening twice, in Linux and in Android, would be worse.
    private fun isOpenedInLinux(context: Context, url: String): DaemonResult<Boolean> {
        val launched = DaemonConnection.withClient { client -> launch(context, client, url) }
        if (launched is DaemonResult.Failed) return DaemonResult.Failed(launched.error)
        val launch = launched.valueOrNull() ?: return DaemonResult.Ok(true)
        val status = DaemonConnection.withClient { it.launchStatus(launch, STATUS_WAIT_MS) }.valueOrNull() ?: return DaemonResult.Ok(true)
        return DaemonResult.Ok(LinuxBrowser.isOpened(status))
    }

    // The container comes up with the current network first, as for an app opened from the launcher; then the browser
    // runs, followed by the daemon: the launch id, null from a daemon that does not follow launches.
    private fun launch(context: Context, client: ContainerClient<FileDescriptor>, url: String): DaemonResult<String?> {
        val prefs = LinuxBrowserPrefs(context)
        val containers = client.list().valueOrNull().orEmpty()
        val name = LinuxBrowser.containerOf(containers.map { it.name }, prefs.container)
            ?: return DaemonResult.Failed(ContainerError.NOT_FOUND)
        if (containers.first { it.name == name }.state != ContainerState.RUNNING) {
            toast(context, context.getString(R.string.linux_browser_starting, name))
        }
        NetworkPolicyService.start(context)
        val started = client.start(name, findDnsServers(context), findVpnNetwork(context))
        if (started is DaemonResult.Failed) return DaemonResult.Failed(started.error)
        val apps = prefs.browser?.let { client.apps(name, findLocale()).valueOrNull() }.orEmpty()
        val argv = LinuxBrowser.commandOf(url, LinuxBrowser.browserOf(LinuxBrowser.browsersOf(apps), prefs.browser))
        return client.launch(name, argv, LinuxBrowser.ENVIRONMENT)
    }

    // Never this app again: the only other app for the link opens it, with several Android asks which one.
    private fun openInAndroid(context: Context, url: String) {
        val view = Intent(Intent.ACTION_VIEW, Uri.parse(url)).addCategory(Intent.CATEGORY_BROWSABLE)
        val others = context.packageManager.queryIntentActivities(view, PackageManager.MATCH_DEFAULT_ONLY)
            .map { it.activityInfo }
            .filter { it.packageName != context.packageName }
        if (others.isEmpty()) return toast(context, context.getString(R.string.linux_browser_no_android_browser))
        val target = others.singleOrNull()?.let { Intent(view).setClassName(it.packageName, it.name) }
            ?: Intent.createChooser(view, null)
                .putExtra(Intent.EXTRA_EXCLUDE_COMPONENTS, arrayOf(ComponentName(context, LinuxBrowserPrefs.ALIAS)))
        try {
            context.startActivity(target.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        } catch (e: ActivityNotFoundException) {
            toast(context, context.getString(R.string.linux_browser_no_android_browser))
        }
    }

    /** `pt_BR`, as pc-containerd's `apps` takes it. */
    private fun findLocale(): String =
        Locale.getDefault().let { listOf(it.language, it.country).filter(String::isNotEmpty).joinToString("_") }

    private fun toast(context: Context, message: String) {
        context.mainExecutor.execute { Toast.makeText(context, message, Toast.LENGTH_LONG).show() }
    }
}
