package org.lineageos.pcterminal.browser

import android.app.Activity
import android.os.Bundle

/**
 * The "Linux browser" (README, "Linux browser"), reached through the LinuxBrowser alias, which Android lists among
 * the browsers only while the Settings switch is on: hands the link to [LinuxLinks] and goes away without a window
 * (Theme.NoDisplay, finished before it resumes).
 */
class LinuxBrowserActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val url = intent?.dataString.orEmpty()
        // The compositor shares this app's uid, so Android names it here; other apps may stay unnamed (null).
        val caller = launchedFromPackage
        finish()
        LinuxLinks.open(applicationContext, url, caller)
    }
}
