package org.lineageos.pcterminal

import android.accessibilityservice.AccessibilityServiceInfo
import android.content.Context
import android.view.accessibility.AccessibilityManager
import org.lineageos.pcterminal.core.Features
import org.lineageos.pcterminal.core.LinuxScreenReader
import org.lineageos.pcterminal.core.valueOrNull

/**
 * Turns on the screen reader of the Linux apps once while Android's is on (core's [LinuxScreenReader], README "Screen
 * reader"): at an install, when the Terminal opens and when the network watch starts (at unlock and from the
 * compositor's launcher entries), so containers made before also get Orca at their next start.
 */
object ScreenReaderFollower {
    private const val PREFS = "settings"
    private const val KEY_CHOSEN = "linux_screen_reader_chosen"

    /** TalkBack, BackTalk or any service that speaks: touch exploration alone can be off on a PC without a touch screen. */
    fun isAndroidReaderOn(context: Context): Boolean {
        val manager = context.getSystemService(AccessibilityManager::class.java) ?: return false
        return manager.isTouchExplorationEnabled ||
            manager.getEnabledAccessibilityServiceList(AccessibilityServiceInfo.FEEDBACK_SPOKEN).isNotEmpty()
    }

    /** Off the main thread. The switches after turning it on, or null when nothing was sent. */
    fun follow(context: Context): Features? {
        if (isChosen(context) || !isAndroidReaderOn(context)) return null
        val features = DaemonConnection.withClient { it.features() }.valueOrNull()
        if (LinuxScreenReader.isSettled(hasChosen = false, features = features)) markChosen(context)
        val update = LinuxScreenReader.buildFollowUpdate(isAndroidReaderOn = true, hasChosen = false, features = features) ?: return null
        return DaemonConnection.withClient { it.features(update) }.valueOrNull()?.also { markChosen(context) }
    }

    /** The person set the switch: it no longer follows Android's. */
    fun markChosen(context: Context) {
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY_CHOSEN, true).apply()
    }

    private fun isChosen(context: Context) = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY_CHOSEN, false)
}
