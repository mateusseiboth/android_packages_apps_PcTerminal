/*
 * Whether the containers' traffic follows Android's VPN (README, "Network and VPN"). The containers share the
 * host network, and their uids (ids.h) are no app's, so no app VPN covers them: they leave through the physical
 * network. Following means giving the VPN network's id the containers' uid range (netd's `network users add`,
 * what Android does for the apps of a VPN's users). The Terminal app sends the VPN's network id with `network`
 * and `start`; the daemon keeps it and what it applied in <data_root>/<user>/network.json.
 */
#pragma once
#include <stddef.h>

#include "switches.h"
#include "sysops.h"

#define NETWORK_FILE "network.json"
#define VPN_NET_ID_MAX 65535

struct net_state {
	long long vpn_net_id;     /* the active VPN's network id; 0 none */
	long long applied_net_id; /* the network whose rules hold the containers' uid range; 0 none */
	char boot_id[40];         /* the boot the rules belong to: netd forgets them at a reboot */
};

/* "2000000000-2000065535": the host ids of the user's containers. */
void build_container_uid_range(unsigned user, char *out, size_t cap);
void read_net_state(const struct sys_env *env, unsigned user, struct net_state *st);
int save_net_state(const struct sys_env *env, unsigned user, const struct net_state *st);

/* Makes the rules match the switch and the VPN: the containers follow vpn_net_id when the switch says follow,
 * else no VPN. vpn_net_id -1 takes the one kept from the last call. Returns the network id the containers
 * follow now (0 none). A failing netd leaves them on the physical network. */
long long apply_network_policy(const struct sys_env *env, const struct sys_ops *ops, unsigned user, const struct pc_features *f, long long vpn_net_id);
