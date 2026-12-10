/*
 * The containers' uid range on a VPN's network (README, "Network and VPN"): netd's `ndc network users add` and
 * `remove`, which is what ConnectivityService does for the apps of a VPN. The daemon runs as root, which netd's
 * socket accepts.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ids.h"
#include "netpolicy.h"
#include "sysops.h"

#define NDC_PATH "/system/bin/ndc"

/* ndc's exit status says whether netd took the command (it prints and returns 0 even for some errors: the
 * range is checked again by the caller's next call). */
static int run_ndc(const char *verb, long long net_id, const char *range)
{
	char id[24];
	int status = 0;
	snprintf(id, sizeof id, "%lld", net_id);
	pid_t child = fork();
	if (child < 0)
		return -1;
	if (child == 0) {
		int null = open("/dev/null", O_RDWR);
		if (null >= 0) {
			dup2(null, 1);
			dup2(null, 2);
		}
		execl(NDC_PATH, "ndc", "network", "users", verb, id, range, (char *)NULL);
		_exit(127);
	}
	return waitpid(child, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) ? -1 : 0;
}

int linux_sync_vpn(const struct sys_env *env, unsigned user, long long old_id, long long new_id)
{
	char range[32];
	if (env->is_rootless || user > MAX_CONTAINER_USER)
		return 0;
	build_container_uid_range(user, range, sizeof range);
	if (old_id && old_id != new_id)
		run_ndc("remove", old_id, range);
	return new_id ? run_ndc("add", new_id, range) : 0;
}
