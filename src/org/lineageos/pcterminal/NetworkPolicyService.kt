package org.lineageos.pcterminal

import android.app.Service
import android.content.Context
import android.content.Intent
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.os.IBinder
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * Tells pc-containerd when the network changes (the VPN goes up or down, the default network is another one), so
 * the containers' traffic keeps following Android's VPN and every running container has the name servers of the
 * network it uses (README, "Network and VPN"). It keeps running after the window closes and starts again with the app.
 */
class NetworkPolicyService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private var push: Job? = null
    private val callback = object : ConnectivityManager.NetworkCallback() {
        override fun onAvailable(network: Network) = schedulePush()
        override fun onLost(network: Network) = schedulePush()
        override fun onLinkPropertiesChanged(network: Network, linkProperties: android.net.LinkProperties) = schedulePush()
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        val connectivity = getSystemService(ConnectivityManager::class.java) ?: return stopSelf()
        // A VPN comes and goes as a network of its own; the default network covers the physical ones.
        val vpn = NetworkRequest.Builder()
            .addTransportType(NetworkCapabilities.TRANSPORT_VPN)
            .removeCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN)
            .build()
        connectivity.registerNetworkCallback(vpn, callback)
        connectivity.registerDefaultNetworkCallback(callback)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int = START_STICKY

    // A change comes as a burst of callbacks: one request after it settles.
    private fun schedulePush() {
        push?.cancel()
        push = scope.launch {
            delay(SETTLE_MS)
            val dns = findDnsServers(this@NetworkPolicyService)
            val vpn = findVpnNetwork(this@NetworkPolicyService)
            DaemonConnection.withClient { it.network(dns, vpn) }
        }
    }

    override fun onDestroy() {
        getSystemService(ConnectivityManager::class.java)?.let { runCatching { it.unregisterNetworkCallback(callback) } }
        scope.cancel()
    }

    companion object {
        private const val SETTLE_MS = 1_000L

        fun start(context: Context) {
            runCatching { context.startService(Intent(context, NetworkPolicyService::class.java)) }
        }
    }
}
