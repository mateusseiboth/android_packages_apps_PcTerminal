package org.lineageos.pcterminal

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
}
