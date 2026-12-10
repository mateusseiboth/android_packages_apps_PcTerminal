package org.lineageos.pcterminal

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import org.lineageos.pcterminal.core.VpnNetwork

/** The name servers of the network the containers use, for their resolv.conf (at most three, no scoped addresses). */
fun findDnsServers(context: Context): List<String> {
    val connectivity = context.getSystemService(ConnectivityManager::class.java) ?: return emptyList()
    val properties = findContainerNetwork(connectivity)?.let(connectivity::getLinkProperties) ?: return emptyList()
    return properties.dnsServers.mapNotNull { it.hostAddress }.filterNot { '%' in it }.take(MAX_DNS)
}

/**
 * The active network when it is a VPN: its netd id (read from the network handle, `netId << 32 | 0xcafed00d`) and
 * its name servers. The daemon gives the containers' uid range to that network when the person lets them follow
 * the VPN (README, "Network and VPN"); [VpnNetwork.NONE] when no VPN is the active network.
 */
fun findVpnNetwork(context: Context): VpnNetwork {
    val connectivity = context.getSystemService(ConnectivityManager::class.java) ?: return VpnNetwork.NONE
    val active = connectivity.activeNetwork?.takeIf { isVpn(connectivity, it) } ?: return VpnNetwork.NONE
    val netId = (active.networkHandle shr NET_ID_SHIFT).toInt()
    val dns = connectivity.getLinkProperties(active)?.dnsServers.orEmpty().mapNotNull { it.hostAddress }.filterNot { '%' in it }.take(MAX_DNS)
    return VpnNetwork(netId, dns)
}

/**
 * Without the VPN policy (the person lets the containers bypass it, or no VPN is up) the containers share the host
 * network as a uid no app VPN covers, so their traffic leaves through the physical network. A VPN's name server
 * (Tailscale's 100.100.100.100, a WireGuard tunnel address) only answers inside the tunnel: with a VPN up, the
 * physical network's servers are the ones such containers can reach. The daemon swaps in [findVpnNetwork]'s
 * servers when the containers follow the VPN.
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
private const val NET_ID_SHIFT = 32
