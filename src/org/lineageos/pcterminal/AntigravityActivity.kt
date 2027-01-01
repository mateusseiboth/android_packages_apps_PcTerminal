package org.lineageos.pcterminal

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.util.Log
import android.widget.Toast
import org.lineageos.pcterminal.core.Antigravity
import org.lineageos.pcterminal.core.AntigravityBridge
import org.lineageos.pcterminal.core.ContainerError
import org.lineageos.pcterminal.core.valueOrNull

/**
 * Handles `com.android.virtualization.terminal.action.SHARE_DIRECTORY` and
 * `android-terminal://start` handoffs from Google Antigravity, delegating container startup
 * and SSH configuration through `AntigravityProvider`.
 *
 * When no container serves Antigravity yet (or the chosen one is gone), the person picks one or installs a
 * distribution, and the same request carries on with it; backing out answers `RESULT_CANCELED`. Every answer
 * other than `RESULT_OK` is logged with its reason under [TAG] (issue #606: Antigravity only says "canceled").
 */
class AntigravityActivity : Activity() {
    /** One Antigravity request: [run] returns null once Linux is up, [reply] is the result data. */
    private class Request(val run: () -> ContainerError?, val reply: Intent?)

    /** The request waiting for a container; it runs again once one is chosen. */
    private var pending: Request? = null
    private var isAwaitingInstall = false
    private var dialog: AlertDialog? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val callerPkg = launchedFromPackage ?: callingPackage ?: callingActivity?.packageName
        val callerUid = when {
            launchedFromUid != -1 -> launchedFromUid
            callerPkg != null -> runCatching { packageManager.getPackageUid(callerPkg, 0) }.getOrDefault(-1)
            else -> -1
        }
        if (!AntigravityProvider.isAuthorizedCaller(this, callerUid, callerPkg)) {
            return cancel("caller $callerPkg (uid $callerUid) is not Google Antigravity")
        }

        val action = intent?.action
        val data = intent?.data
        when {
            action == Intent.ACTION_VIEW &&
                data?.scheme == Antigravity.SCHEME_ANDROID_TERMINAL &&
                data.host == Antigravity.HOST_START -> handleStart(intent)
            action == Antigravity.ACTION_SHARE_DIRECTORY -> handleShareDirectory(intent)
            else -> cancel("unknown request: action $action, scheme ${data?.scheme}, host ${data?.host}")
        }
    }

    // In desktop mode the window under this one stays resumed, so only the top focus says the person came back.
    override fun onTopResumedActivityChanged(isTopResumedActivity: Boolean) {
        super.onTopResumedActivityChanged(isTopResumedActivity)
        if (!isTopResumedActivity || !isAwaitingInstall) return
        isAwaitingInstall = false
        askForContainer()
    }

    override fun onDestroy() {
        dialog?.dismiss()
        dialog = null
        super.onDestroy()
    }

    private fun handleStart(launchIntent: Intent) {
        val scriptUri = launchIntent.clipData?.takeIf { it.itemCount > 0 }?.getItemAt(0)?.uri
            ?: return cancel("android-terminal://start without a setup script in its ClipData")
        Thread {
            val script = readSetupScript(scriptUri) ?: return@Thread cancel("the setup script could not be read")
            val config = Antigravity.parseSetupScript(script)
                ?: return@Thread cancel("no valid SSH_PUB_KEY or SSH_PORT in the setup script (${Antigravity.describeSetupScript(script)})")
            runRequest(Request({ AntigravityProvider.startVm(this, config.sshKey, config.sshPort) }, reply = null))
        }.start()
    }

    private fun handleShareDirectory(launchIntent: Intent) {
        // Return a clean reply without FLAG_GRANT_* flags.
        val replyIntent = Intent().apply {
            data = launchIntent.data
            launchIntent.extras?.let { putExtras(it) }
        }
        Thread { runRequest(Request({ AntigravityProvider.prepareShare(this) }, replyIntent)) }.start()
    }

    // Off the main thread: the daemon may take minutes to start the container and install its SSH server.
    private fun runRequest(request: Request) {
        val error = request.run() ?: return finishWith(RESULT_OK, request.reply)
        if (AntigravityBridge.isSetupNeeded(error)) {
            return runOnUiThread {
                pending = request
                askForContainer()
            }
        }
        runOnUiThread { Toast.makeText(applicationContext, R.string.antigravity_start_failed, Toast.LENGTH_LONG).show() }
        cancel("the container for Antigravity did not start: ${error.code}", request.reply)
    }

    private fun askForContainer() {
        Log.w(TAG, "no container serves Antigravity, asking the person to choose or install one")
        Thread {
            val containers = DaemonConnection.withClient { it.list() }.valueOrNull().orEmpty()
            val suggested = AntigravityBridge.findSuggestedContainer(containers)
            runOnUiThread { showContainerChoice(containers.map { it.name }, suggested) }
        }.start()
    }

    // With containers already there, one of them is checked (the only one, or a running one) and "Use" takes it, so
    // the person reuses their Linux instead of installing a second one (#776); "Install a distribution" stays.
    private fun showContainerChoice(names: List<String>, suggested: String?) {
        if (isFinishing || isDestroyed) return
        dialog?.dismiss()
        dialog = AlertDialog.Builder(this)
            .setTitle(names.singleOrNull()?.let { getString(R.string.antigravity_use_title, it) }
                ?: getString(R.string.antigravity_setup_title))
            .withChoices(names, suggested)
            .setNeutralButton(R.string.action_install) { _, _ -> openInstall() }
            .setNegativeButton(R.string.action_cancel) { _, _ -> onSetupDeclined() }
            .setOnCancelListener { onSetupDeclined() }
            .show()
            .apply { setCanceledOnTouchOutside(false) }
    }

    private fun AlertDialog.Builder.withChoices(names: List<String>, suggested: String?): AlertDialog.Builder {
        if (names.isEmpty()) return setMessage(R.string.setting_antigravity_no_containers)
        var checked = names.indexOf(suggested).coerceAtLeast(0)
        return setSingleChoiceItems(names.toTypedArray(), checked) { _, which -> checked = which }
            .setPositiveButton(R.string.action_use) { _, _ -> onContainerChosen(names[checked]) }
    }

    private fun onContainerChosen(name: String) {
        val request = pending ?: return
        pending = null
        dialog = AlertDialog.Builder(this)
            .setMessage(R.string.antigravity_starting)
            .setOnCancelListener { cancel("the person closed the start of $name", request.reply) }
            .show()
            .apply { setCanceledOnTouchOutside(false) }
        Thread {
            val error = AntigravityProvider.chooseContainer(this, name)
                ?: return@Thread runRequest(request)
            cancel("$name could not be chosen for Antigravity: ${error.code}", request.reply)
        }.start()
    }

    // The Install page runs in the Terminal's own window; the choice comes back when this one is focused again.
    private fun openInstall() {
        isAwaitingInstall = true
        startActivity(
            Intent(this, MainActivity::class.java)
                .putExtra(MainActivity.EXTRA_SHOW_INSTALL, true)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        )
    }

    private fun onSetupDeclined() = cancel("the person closed the container choice", pending?.reply)

    private fun cancel(reason: String, reply: Intent? = null) {
        Log.w(TAG, "answering RESULT_CANCELED: $reason")
        finishWith(RESULT_CANCELED, reply)
    }

    private fun finishWith(resultCode: Int, reply: Intent?) = runOnUiThread {
        dialog?.dismiss()
        dialog = null
        setResult(resultCode, reply)
        finish()
    }

    private fun readSetupScript(uri: Uri): String? = runCatching {
        val stream = contentResolver.openInputStream(uri) ?: error("no stream for $uri")
        stream.use {
            val buffer = ByteArray(MAX_SETUP_SCRIPT_BYTES)
            var total = 0
            while (total < buffer.size) {
                val read = it.read(buffer, total, buffer.size - total)
                if (read <= 0) break
                total += read
            }
            String(buffer, 0, total, Charsets.UTF_8)
        }
    }.onFailure { Log.w(TAG, "reading the setup script failed", it) }.getOrNull()

    companion object {
        private const val TAG = "PcTerminalAntigravity"
        private const val MAX_SETUP_SCRIPT_BYTES = 64 * 1024
    }
}
