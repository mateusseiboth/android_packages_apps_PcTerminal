package org.lineageos.pcterminal

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities

/** The name servers of the network the containers use, for their resolv.conf (at most three, no scoped addresses). */
fun findDnsServers(context: Context): List<String> {
    val connectivity = context.getSystemService(ConnectivityManager::class.java) ?: return emptyList()
    val properties = findContainerNetwork(connectivity)?.let(connectivity::getLinkProperties) ?: return emptyList()
    return properties.dnsServers.mapNotNull { it.hostAddress }.filterNot { '%' in it }.take(MAX_DNS)
}

/**
 * The containers share the host network as root, a uid no app VPN covers, so their traffic leaves through the
 * physical network even while a VPN is this app's active network. A VPN's name server (Tailscale's 100.100.100.100,
 * a WireGuard tunnel address) only answers inside the tunnel: with a VPN up, the physical network's servers are
 * the ones the containers can reach.
 */
private fun findContainerNetwork(connectivity: ConnectivityManager): Network? {
    val active = connectivity.activeNetwork ?: return null
    if (!isVpn(connectivity, active)) return active
    @Suppress("DEPRECATION")
    return connectivity.allNetworks.firstOrNull { isPhysicalInternet(connectivity, it) } ?: active
}

private fun isVpn(connectivity: ConnectivityManager, network: Network): Boolean =
    connectivity.getNetworkCapabilities(network)?.hasTransport(NetworkCapabilities.TRANSPORT_VPN) == true

private fun isPhysicalInternet(connectivity: ConnectivityManager, network: Network): Boolean {
    val capabilities = connectivity.getNetworkCapabilities(network) ?: return false
    return capabilities.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN) &&
        capabilities.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
}

private const val MAX_DNS = 3
