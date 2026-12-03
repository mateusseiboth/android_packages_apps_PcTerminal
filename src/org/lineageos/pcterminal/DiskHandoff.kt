package org.lineageos.pcterminal

import android.content.Context
import android.os.SystemClock
import android.os.storage.StorageManager
import android.os.storage.VolumeInfo
import android.util.Log

private const val TAG = "PcTerminal"

/**
 * A USB drive on its way to a container and back (README, "USB devices and drives"). vold lets go of the drive's
 * volumes first (StorageManager, as PcDisks does), the daemon then gives the container the whole disk, and the
 * volumes are mounted again when the disk comes back: the person gives it back, the container stops, or the
 * daemon says nobody holds it any more. The volumes handed over are kept in the app's preferences, so a restart
 * of the app still gives them back.
 */
class DiskHandoff private constructor(context: Context) {
    private val manager = context.getSystemService(StorageManager::class.java)
    private val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
    private val pending = mutableSetOf<String>()

    /** The names of the disks (sda) whose volumes are with Linux. */
    @Synchronized
    fun findHeldDisks(): Set<String> = prefs.all.keys.toSet()

    /** The public volumes vold made of the disk (a partition each, or the disk itself without a table). */
    private fun findVolumes(disk: String): List<VolumeInfo> = manager.volumes.filter { volume ->
        volume.getType() == VolumeInfo.TYPE_PUBLIC && volume.getDisk()?.sysPath?.substringAfterLast('/') == disk
    }

    private fun isInUse(volume: VolumeInfo) = volume.getState() in IN_USE_STATES

    /** Unmounts the disk's volumes, waiting until vold is done; false when one stays mounted. */
    @Synchronized
    fun release(disk: String): Boolean {
        val volumes = findVolumes(disk)
        pending += disk
        prefs.edit().putStringSet(disk, volumes.map { it.getId() }.toSet()).apply()
        volumes.filter(::isInUse).forEach { call("unmount", it.getId()) { id -> manager.unmount(id) } }
        val until = SystemClock.elapsedRealtime() + UNMOUNT_WAIT_MS
        while (findVolumes(disk).any(::isInUse) && SystemClock.elapsedRealtime() < until) Thread.sleep(POLL_MS)
        return findVolumes(disk).none(::isInUse)
    }

    /** The daemon holds the disk now. */
    @Synchronized
    fun confirm(disk: String) {
        pending -= disk
    }

    /** Mounts the volumes handed over (the ones vold still has) and forgets the disk. */
    @Synchronized
    fun giveBack(disk: String) {
        val ids = prefs.getStringSet(disk, emptySet()).orEmpty()
        manager.volumes.filter { it.getId() in ids && it.getState() == VolumeInfo.STATE_UNMOUNTED }
            .forEach { call("mount", it.getId()) { id -> manager.mount(id) } }
        forget(disk)
    }

    private fun forget(disk: String) {
        pending -= disk
        prefs.edit().remove(disk).apply()
    }

    /**
     * Compares the disks with the daemon's list: a disk nobody holds is given back, a disk that is gone is
     * forgotten (vold mounts it again by itself when it is plugged in), and a disk that is held and that vold
     * mounted anyway (the Mount button in Settings) is unmounted again, so the two systems never share it.
     */
    @Synchronized
    fun reconcile(disks: Map<String, String?>) {
        for (disk in findHeldDisks() - pending) {
            when {
                disk !in disks -> forget(disk)
                disks[disk] == null -> giveBack(disk)
                else -> findVolumes(disk).filter(::isInUse).forEach { call("unmount", it.getId()) { id -> manager.unmount(id) } }
            }
        }
    }

    private fun call(what: String, id: String, action: (String) -> Unit) {
        try {
            action(id)
        } catch (error: RuntimeException) {
            Log.w(TAG, "Cannot $what $id", error)
        }
    }

    companion object {
        private const val PREFS = "disk_handoff"
        private const val UNMOUNT_WAIT_MS = 20_000L
        private const val POLL_MS = 200L
        private val IN_USE_STATES = setOf(
            VolumeInfo.STATE_MOUNTED,
            VolumeInfo.STATE_MOUNTED_READ_ONLY,
            VolumeInfo.STATE_CHECKING,
            VolumeInfo.STATE_EJECTING,
        )

        @Volatile
        private var instance: DiskHandoff? = null

        fun of(context: Context): DiskHandoff =
            instance ?: synchronized(this) { instance ?: DiskHandoff(context.applicationContext).also { instance = it } }
    }
}
