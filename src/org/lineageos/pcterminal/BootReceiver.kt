package org.lineageos.pcterminal

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/**
 * Starts the network policy when the user's session is up, so the containers follow Android's VPN without the
 * Terminal window being opened. The service stops itself at once when the user has no container.
 */
class BootReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) = NetworkPolicyService.start(context)
}
