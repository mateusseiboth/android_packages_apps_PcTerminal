package org.lineageos.pcterminal.store

import android.content.Intent
import android.content.res.Configuration
import android.os.Bundle
import android.view.WindowInsetsController
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.lifecycle.ViewModelProvider
import org.lineageos.pcterminal.TerminalDisplay
import org.lineageos.pcterminal.ui.PcTerminalTheme

/**
 * "Linux apps" (README, "App store"): Flathub's apps and the container distro's, installed with flatpak or the
 * distro's package manager in one of the person's containers. A launcher entry of its own in the Terminal's package,
 * which pc-containerd trusts (android.uid.system).
 */
class StoreActivity : ComponentActivity() {
    private val viewModel by lazy { ViewModelProvider(this)[StoreViewModel::class.java] }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            PcTerminalTheme {
                StoreWindow(viewModel)
            }
        }
        if (savedInstanceState == null) showRequested(intent)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        showRequested(intent)
    }

    // An app opened from here has no launcher entry to match yet: its window opens on this window's display, as for an
    // app typed in a Terminal tab.
    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        TerminalDisplay.report(this, display.displayId.takeIf { hasFocus })
    }

    override fun onMovedToDisplay(displayId: Int, config: Configuration) {
        super.onMovedToDisplay(displayId, config)
        if (hasWindowFocus()) TerminalDisplay.report(this, displayId)
    }

    override fun onDestroy() {
        TerminalDisplay.report(this, null)
        super.onDestroy()
    }

    // uiMode is in configChanges, as in MainActivity: the caption's light or dark look is updated by hand.
    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        val isNight = newConfig.uiMode and Configuration.UI_MODE_NIGHT_MASK == Configuration.UI_MODE_NIGHT_YES
        val light = WindowInsetsController.APPEARANCE_LIGHT_CAPTION_BARS or
            WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS or
            WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS
        window.insetsController?.setSystemBarsAppearance(if (isNight) 0 else light, light)
    }

    private fun showRequested(intent: Intent) {
        val tab = intent.getStringExtra(EXTRA_TAB)?.let { name -> StoreTab.entries.firstOrNull { it.name == name } ?: OLD_TABS[name] } ?: return
        viewModel.showFromNotification(intent.getStringExtra(EXTRA_CONTAINER), tab)
    }

    companion object {
        const val EXTRA_TAB = "org.lineageos.pcterminal.extra.STORE_TAB"
        const val EXTRA_CONTAINER = "org.lineageos.pcterminal.extra.STORE_CONTAINER"

        /** Notifications posted before the Updates tab joined the Installed page. */
        private val OLD_TABS = mapOf("UPDATES" to StoreTab.INSTALLED)
    }
}
