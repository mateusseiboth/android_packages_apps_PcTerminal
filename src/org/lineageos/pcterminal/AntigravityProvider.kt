package org.lineageos.pcterminal

import android.content.ContentProvider
import android.content.ContentValues
import android.content.Context
import android.content.pm.PackageManager
import android.database.Cursor
import android.net.Uri
import android.os.Binder
import android.os.Bundle
import android.os.Process
import android.util.Log
import java.io.FileDescriptor
import org.lineageos.pcterminal.core.Antigravity
import org.lineageos.pcterminal.core.AntigravityBridge
import org.lineageos.pcterminal.core.ContainerClient
import org.lineageos.pcterminal.core.ContainerError
import org.lineageos.pcterminal.core.DaemonResult
import org.lineageos.pcterminal.core.VmStatus
import org.lineageos.pcterminal.core.valueOrNull

/**
 * AVF terminal provider (`com.android.virtualization.terminal.provider`) exposed to Google Antigravity,
 * backed by the container chosen in Settings.
 */
class AntigravityProvider : ContentProvider() {
    override fun onCreate(): Boolean = true

    override fun call(method: String, arg: String?, extras: Bundle?): Bundle {
        val app = requireAuthorized()
        return when (method) {
            Antigravity.METHOD_GET_VM_STATUS -> queryStatus().toBundle()
            // pc-containerd containers share the host network namespace, so container ports are already reachable on loopback.
            Antigravity.METHOD_SET_AUTO_PORT_FORWARD -> resultBundle(true)
            Antigravity.METHOD_START_VM -> handleStartVm(app, extras)
            Antigravity.METHOD_PREPARE_DIRECTORY_SHARE -> resultBundle(prepareShare(app) == null)
            else -> Bundle()
        }
    }

    override fun query(
        uri: Uri,
        projection: Array<out String>?,
        selection: String?,
        selectionArgs: Array<out String>?,
        sortOrder: String?,
    ): Cursor? {
        requireAuthorized()
        return null
    }

    override fun getType(uri: Uri): String? {
        requireAuthorized()
        return null
    }

    override fun insert(uri: Uri, values: ContentValues?): Uri? {
        requireAuthorized()
        return null
    }

    override fun delete(uri: Uri, selection: String?, selectionArgs: Array<out String>?): Int {
        requireAuthorized()
        return 0
    }

    override fun update(uri: Uri, values: ContentValues?, selection: String?, selectionArgs: Array<out String>?): Int {
        requireAuthorized()
        return 0
    }

    private fun requireAuthorized(): Context {
        val app = context ?: throw SecurityException("Provider context unavailable")
        val uid = Binder.getCallingUid()
        val caller = callingPackage
        if (!isAuthorizedCaller(app, uid, caller)) {
            throw SecurityException("Caller $caller (uid=$uid) is not authorized to access ${Antigravity.PROVIDER_AUTHORITY}")
        }
        return app
    }

    private fun handleStartVm(app: Context, extras: Bundle?): Bundle {
        val sshKey = if (extras?.containsKey(Antigravity.KEY_SSH_KEY) == true) {
            val raw = extras.getString(Antigravity.KEY_SSH_KEY) ?: return rejectStart("ssh_key is not a string")
            Antigravity.validateSshPublicKey(raw) ?: return rejectStart("ssh_key is not an OpenSSH public key")
        } else {
            null
        }
        val sshPort = if (extras?.containsKey(Antigravity.KEY_SSH_PORT) == true) {
            val port = extras.getInt(Antigravity.KEY_SSH_PORT)
            if (!Antigravity.isValidSshPort(port)) return rejectStart("ssh_port $port is out of range")
            port
        } else {
            null
        }
        return resultBundle(startVm(app, sshKey, sshPort) == null)
    }

    private fun rejectStart(reason: String): Bundle {
        Log.w(TAG, "startVm refused: $reason")
        return resultBundle(false)
    }

    private fun queryStatus(): VmStatus =
        DaemonConnection.withClient { client ->
            DaemonResult.Ok(AntigravityBridge.queryVmStatus(client))
        }.valueOrNull() ?: VmStatus.ABSENT

    companion object {
        val VM_STATUS_URI: Uri = Uri.parse(Antigravity.URI_VM_STATUS)

        private const val TAG = "PcTerminalAntigravity"

        /**
         * Starts the container chosen for Antigravity with its SSH key and port: null when it is up, else the
         * daemon's error ([ContainerError.NOT_FOUND] when no container is chosen or it is gone).
         */
        fun startVm(context: Context, sshKey: String?, sshPort: Int?): ContainerError? {
            val app = context.applicationContext
            val dns = findDnsServers(app)
            val vpn = findVpnNetwork(app)
            return runDaemon(app, "startVm") { client -> AntigravityBridge.startVm(client, dns, vpn, sshKey, sshPort) }
        }

        fun prepareShare(context: Context): ContainerError? {
            val app = context.applicationContext
            val dns = findDnsServers(app)
            val vpn = findVpnNetwork(app)
            return runDaemon(app, "prepareDirectoryShare") { client -> AntigravityBridge.prepareDirectoryShare(client, dns, vpn) }
        }

        /** Makes [name] the container that serves Antigravity, as Settings -> Google Antigravity does. */
        fun chooseContainer(context: Context, name: String): ContainerError? =
            runDaemon(context.applicationContext, "chooseContainer") { client -> AntigravityBridge.chooseContainer(client, name) }

        private fun runDaemon(
            app: Context,
            what: String,
            call: (ContainerClient<FileDescriptor>) -> ContainerError?,
        ): ContainerError? {
            val result = DaemonConnection.withClient { client -> DaemonResult.Ok(call(client)) }
            val error = (result as? DaemonResult.Failed)?.error ?: result.valueOrNull()
            if (error != null) {
                Log.w(TAG, "$what failed: ${error.code}")
                return error
            }
            notifyChange(app)
            return null
        }

        fun notifyChange(context: Context) {
            context.contentResolver.notifyChange(VM_STATUS_URI, null)
        }

        fun isAuthorizedCaller(context: Context, callingUid: Int, callingPackage: String?): Boolean {
            if (callingUid == Process.myUid()) return true
            if (callingPackage == null) return false
            val pm = context.packageManager
            val uidMatches = runCatching { pm.getPackageUid(callingPackage, 0) == callingUid }.getOrDefault(false)
            val hasCert = runCatching {
                pm.hasSigningCertificate(
                    callingPackage,
                    Antigravity.GOOGLE_ANTIGRAVITY_CERT_SHA256_BYTES,
                    PackageManager.CERT_INPUT_SHA256,
                )
            }.getOrDefault(false)
            return uidMatches && Antigravity.isAuthorizedCaller(callingPackage, hasCert)
        }
    }
}

private fun resultBundle(result: Boolean): Bundle = Bundle().apply {
    putBoolean(Antigravity.KEY_RESULT, result)
}

private fun VmStatus.toBundle(): Bundle = Bundle().apply {
    putBoolean(Antigravity.KEY_IS_INSTALLED, isInstalled)
    putBoolean(Antigravity.KEY_IS_RUNNING, isRunning)
    putBoolean(Antigravity.KEY_IS_INSTALLING, isInstalling)
    putBoolean(Antigravity.KEY_IS_FOREGROUND, isForeground)
}
