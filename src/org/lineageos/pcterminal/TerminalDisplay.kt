package org.lineageos.pcterminal

import android.content.ComponentName
import android.content.Context
import android.content.Intent

/**
 * Tells PcWayland which display the focused Terminal window is on (null: none has the focus). A Linux app typed in
 * a tab has no launcher entry for the compositor to match, so its window opens on this display. Goes to PcWayland's
 * receiver only, which only a holder of its signature permission may reach.
 */
object TerminalDisplay {
    private const val WAYLAND_PACKAGE = "org.lineageos.pcwayland"
    private const val RECEIVER = "org.lineageos.pcwayland.TerminalDisplayReceiver"

    /** Same extra as PcWayland's TerminalDisplayReceiver: change both together. */
    private const val EXTRA_DISPLAY = "org.lineageos.pcterminal.extra.DISPLAY"

    fun report(context: Context, displayId: Int?) {
        val intent = Intent().setComponent(ComponentName(WAYLAND_PACKAGE, RECEIVER))
        displayId?.let { intent.putExtra(EXTRA_DISPLAY, it) }
        runCatching { context.sendBroadcast(intent) }
    }
}
