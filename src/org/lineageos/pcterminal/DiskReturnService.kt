package org.lineageos.pcterminal

import android.app.Service
import android.content.Context
import android.content.Intent
import android.os.IBinder
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import org.lineageos.pcterminal.core.valueOrNull

/**
 * Gives the drives back to Android (DiskHandoff) as soon as no container holds them: the daemon cannot ask vold
 * to mount, so this looks at its disk list while any drive is with Linux, and stops when none is. It keeps
 * running after the window closes and starts again with the app (README, "USB devices and drives").
 */
class DiskReturnService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private var job: Job? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (job?.isActive != true) job = scope.launch { watch() }
        return START_STICKY
    }

    private suspend fun watch() {
        val handoff = DiskHandoff.of(this)
        while (handoff.findHeldDisks().isNotEmpty()) {
            val disks = DaemonConnection.withClient { it.usbDisks() }.valueOrNull()
            if (disks != null) handoff.reconcile(disks.associate { it.name to it.container })
            delay(EVERY_MS)
        }
        stopSelf()
    }

    override fun onDestroy() {
        scope.coroutineContext[Job]?.cancel()
    }

    companion object {
        private const val EVERY_MS = 3_000L

        /** Starts the service when a drive is with Linux. */
        fun start(context: Context) {
            if (DiskHandoff.of(context).findHeldDisks().isEmpty()) return
            runCatching { context.startService(Intent(context, DiskReturnService::class.java)) }
        }
    }
}
