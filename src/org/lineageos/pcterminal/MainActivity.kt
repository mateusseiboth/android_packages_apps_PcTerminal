package org.lineageos.pcterminal

import android.content.Intent
import android.content.res.Configuration
import android.os.Bundle
import android.view.WindowInsetsController
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.lifecycle.ViewModelProvider
import org.lineageos.pcterminal.ui.PcTerminalTheme
import org.lineageos.pcterminal.ui.TerminalApp

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val viewModel = ViewModelProvider(this)[TerminalViewModel::class.java]
        setContent {
            PcTerminalTheme {
                TerminalApp(viewModel)
            }
        }
        DropDown.registerKey(this)
        if (savedInstanceState == null) {
            runRequested(intent)
            showRequested(intent)
            if (DropDown.isToggle(intent)) DropDown.showLater(this, DropDown.FIRST_SHOW_DELAY_MS)
        }
    }

    override fun onTopResumedActivityChanged(isTopResumedActivity: Boolean) {
        super.onTopResumedActivityChanged(isTopResumedActivity)
        DropDown.onTopChanged(isTopResumedActivity)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        if (DropDown.isToggle(intent)) return DropDown.toggle(this)
        runRequested(intent)
        showRequested(intent)
    }

    // The notifications of Linux updates open the containers' page (updates/LinuxUpdates.kt); Antigravity's
    // container choice opens the Install page (AntigravityActivity).
    private fun showRequested(intent: Intent) {
        val page = REQUESTED_PAGES.entries.firstOrNull { intent.getBooleanExtra(it.key, false) }?.value ?: return
        ViewModelProvider(this)[TerminalViewModel::class.java].showWhenLoaded(page)
    }

    // PcWayland opens the window of an app typed in a tab on this window's display, while this window has the focus.
    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        TerminalDisplay.report(this, if (hasFocus) display.displayId else null)
    }

    override fun onMovedToDisplay(displayId: Int, config: Configuration) {
        super.onMovedToDisplay(displayId, config)
        if (hasWindowFocus()) TerminalDisplay.report(this, displayId)
    }

    override fun onDestroy() {
        TerminalDisplay.report(this, null)
        super.onDestroy()
    }

    // Only through RunActivity, which only the system's apps may start: MainActivity itself is exported for
    // the launcher, and a command from any app must not run in a container.
    private fun runRequested(intent: Intent) {
        if (intent.component?.className != RUN_ACTIVITY || intent.action != ACTION_RUN) return
        val container = intent.getStringExtra(EXTRA_CONTAINER) ?: return
        val argv = intent.getStringArrayExtra(EXTRA_ARGV)?.toList() ?: return
        ViewModelProvider(this)[TerminalViewModel::class.java].runCommand(container, argv, intent.getStringExtra(EXTRA_CWD))
    }

    // These activities declare uiMode in configChanges, so a theme switch does not recreate them and the
    // caption the shell draws (it reads the window's light/dark system bars appearance, set once from
    // the theme at creation) would keep the old color. Update it by hand on a live switch.
    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        val isNight = newConfig.uiMode and Configuration.UI_MODE_NIGHT_MASK == Configuration.UI_MODE_NIGHT_YES
        val light = WindowInsetsController.APPEARANCE_LIGHT_CAPTION_BARS or
            WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS or
            WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS
        window.insetsController?.setSystemBarsAppearance(if (isNight) 0 else light, light)
    }

    companion object {
        /** Runs a Linux app made for a terminal in a new tab (PcWayland's launcher entries, README "Terminal apps"). */
        const val ACTION_RUN = "org.lineageos.pcterminal.action.RUN"
        const val EXTRA_CONTAINER = "org.lineageos.pcterminal.extra.CONTAINER"
        const val EXTRA_ARGV = "org.lineageos.pcterminal.extra.ARGV"
        const val EXTRA_CWD = "org.lineageos.pcterminal.extra.CWD"
        const val RUN_ACTIVITY = "org.lineageos.pcterminal.RunActivity"

        /** Opens the Manage containers page, where each container's updates are. */
        const val EXTRA_SHOW_MANAGE = "org.lineageos.pcterminal.extra.SHOW_MANAGE"

        /** Opens the Install page, to add a distribution for Google Antigravity. */
        const val EXTRA_SHOW_INSTALL = "org.lineageos.pcterminal.extra.SHOW_INSTALL"

        private val REQUESTED_PAGES = mapOf(EXTRA_SHOW_MANAGE to Page.MANAGE, EXTRA_SHOW_INSTALL to Page.INSTALL)
    }
}
