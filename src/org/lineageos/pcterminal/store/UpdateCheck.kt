package org.lineageos.pcterminal.store

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.job.JobInfo
import android.app.job.JobParameters
import android.app.job.JobScheduler
import android.app.job.JobService
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import org.lineageos.pcterminal.DaemonConnection
import org.lineageos.pcterminal.R
import org.lineageos.pcterminal.core.ContainerState
import org.lineageos.pcterminal.core.flatpak.AppUpdate
import org.lineageos.pcterminal.core.flatpak.FlatpakScripts
import org.lineageos.pcterminal.core.valueOrNull

/** The store's choices, per Android user: the container it works on and whether updates are announced. */
class StorePrefs(context: Context) {
    private val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    var container: String?
        get() = prefs.getString(KEY_CONTAINER, null)
        set(value) = prefs.edit().putString(KEY_CONTAINER, value).apply()

    /** Off by default: the daily check and its notification are opt-in. */
    var isNotifyingUpdates: Boolean
        get() = prefs.getBoolean(KEY_NOTIFY, false)
        set(value) = prefs.edit().putBoolean(KEY_NOTIFY, value).apply()

    private companion object {
        const val PREFS = "store"
        const val KEY_CONTAINER = "container"
        const val KEY_NOTIFY = "notify_updates"
    }
}

/**
 * The daily look for Flatpak updates (README, "App store"): a JobScheduler job, only with a network, that asks
 * flatpak in every RUNNING container (a check never starts one) and posts one notification when some app has an
 * update; tapping it opens the store's Installed page, updates on top. Ids 52901 to 52909 are the store's (job and notification).
 */
object UpdateCheck {
    const val JOB_ID = 52901
    const val NOTIFICATION_ID = 52901
    const val CHANNEL = "store_updates"
    private const val DAY_MS = 24L * 60 * 60 * 1000

    fun schedule(context: Context, isOn: Boolean) {
        val scheduler = context.getSystemService(JobScheduler::class.java) ?: return
        if (!isOn) return scheduler.cancel(JOB_ID)
        if (scheduler.getPendingJob(JOB_ID) != null) return
        val job = JobInfo.Builder(JOB_ID, ComponentName(context, UpdateCheckJob::class.java))
            .setPeriodic(DAY_MS)
            .setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY)
            .setPersisted(true)
            .build()
        scheduler.schedule(job)
    }

    /** The updates of the running containers that have flatpak, by container. */
    fun findUpdates(context: Context): Map<String, List<AppUpdate>> {
        val containers = DaemonConnection.withClient { it.list() }.valueOrNull().orEmpty().filter { it.state == ContainerState.RUNNING }
        val runner = FlatpakRunner(context)
        return containers.associate { container ->
            val result = runner.run(container.name, FlatpakScripts.updates()).valueOrNull()
            container.name to result?.takeIf { it.isOk }?.let { FlatpakScripts.parseUpdates(it.output) }.orEmpty()
        }.filterValues { it.isNotEmpty() }
    }

    fun announce(context: Context, updates: Map<String, List<AppUpdate>>) {
        val manager = context.getSystemService(NotificationManager::class.java) ?: return
        val count = updates.values.sumOf { it.size }
        if (count == 0) return manager.cancel(NOTIFICATION_ID)
        manager.createNotificationChannel(
            NotificationChannel(CHANNEL, context.getString(R.string.store_updates_channel), NotificationManager.IMPORTANCE_LOW),
        )
        val open = Intent(context, StoreActivity::class.java)
            .putExtra(StoreActivity.EXTRA_TAB, StoreTab.INSTALLED.name)
            .putExtra(StoreActivity.EXTRA_CONTAINER, updates.keys.first())
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TOP)
        val notification = Notification.Builder(context, CHANNEL)
            .setSmallIcon(R.drawable.ic_store_foreground)
            .setContentTitle(context.resources.getQuantityString(R.plurals.store_updates_title, count, count))
            .setContentText(context.getString(R.string.store_updates_text))
            .setContentIntent(PendingIntent.getActivity(context, 0, open, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT))
            .setAutoCancel(true)
            .build()
        manager.notify(NOTIFICATION_ID, notification)
    }
}

class UpdateCheckJob : JobService() {
    override fun onStartJob(params: JobParameters): Boolean {
        Thread {
            val updates = runCatching { UpdateCheck.findUpdates(this) }.getOrDefault(emptyMap())
            UpdateCheck.announce(this, updates)
            jobFinished(params, false)
        }.start()
        return true
    }

    override fun onStopJob(params: JobParameters): Boolean = true
}
