package org.lineageos.pcterminal.browser

import android.content.ComponentName
import android.content.Context
import android.content.pm.PackageManager

/**
 * The Linux browser's settings, per Android user (README, "Linux browser"). On or off is the state of the
 * LinuxBrowser alias itself, disabled in the manifest: only while it is enabled does Android list it among the
 * browsers. The container and the browser are the person's choices; null means the first container and xdg-open.
 */
class LinuxBrowserPrefs(private val context: Context) {
    private val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
    private val alias = ComponentName(context, ALIAS)

    var isOn: Boolean
        get() = context.packageManager.getComponentEnabledSetting(alias) == PackageManager.COMPONENT_ENABLED_STATE_ENABLED
        // Off goes back to the manifest's state (disabled), so Android drops it from the browsers and the browser role.
        set(value) = context.packageManager.setComponentEnabledSetting(alias, ALIAS_STATES.getValue(value), PackageManager.DONT_KILL_APP)

    var container: String?
        get() = prefs.getString(KEY_CONTAINER, null)
        set(value) = prefs.edit().putString(KEY_CONTAINER, value).apply()

    /** The desktop id of the chosen browser in [container]; null is xdg-open. */
    var browser: String?
        get() = prefs.getString(KEY_BROWSER, null)
        set(value) = prefs.edit().putString(KEY_BROWSER, value).apply()

    companion object {
        /** The activity-alias of the manifest that handles http and https. */
        const val ALIAS = "org.lineageos.pcterminal.LinuxBrowser"
        private const val PREFS = "linux_browser"
        private const val KEY_CONTAINER = "container"
        private const val KEY_BROWSER = "browser"
        private val ALIAS_STATES = mapOf(
            true to PackageManager.COMPONENT_ENABLED_STATE_ENABLED,
            false to PackageManager.COMPONENT_ENABLED_STATE_DEFAULT,
        )
    }
}
