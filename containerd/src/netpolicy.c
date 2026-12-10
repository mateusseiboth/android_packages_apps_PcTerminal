#define _GNU_SOURCE
#include "netpolicy.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "ids.h"
#include "json.h"
#include "util.h"

void build_container_uid_range(unsigned user, char *out, size_t cap)
{
	unsigned first = find_host_id_base(user);
	snprintf(out, cap, "%u-%u", first, first + CONTAINER_ID_COUNT - 1);
}

static void build_state_path(const struct sys_env *env, unsigned user, char *out, size_t cap)
{
	snprintf(out, cap, "%s/%u/" NETWORK_FILE, env->data_root, user);
}

static void read_boot_id(const struct sys_env *env, char *out, size_t cap)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/sys/kernel/random/boot_id", env->proc);
	if (read_text_file(path, out, cap))
		out[0] = 0;
	out[strcspn(out, "\n")] = 0;
}

void read_net_state(const struct sys_env *env, unsigned user, struct net_state *st)
{
	static char text[512];
	char path[PATH_MAX], boot[sizeof st->boot_id];
	*st = (struct net_state){ 0 };
	build_state_path(env, user, path, sizeof path);
	if (read_text_file(path, text, sizeof text))
		return;
	struct json *j = json_parse(text);
	read_boot_id(env, boot, sizeof boot);
	const char *saved = json_string(j, "boot_id");
	json_int(j, "vpn_net_id", &st->vpn_net_id);
	/* Rules of another boot are gone with it. */
	if (saved && !strcmp(saved, boot))
		json_int(j, "applied_net_id", &st->applied_net_id);
	json_free(j);
}

int save_net_state(const struct sys_env *env, unsigned user, const struct net_state *st)
{
	char path[PATH_MAX], boot[sizeof st->boot_id];
	struct jw w;
	read_boot_id(env, boot, sizeof boot);
	jw_init(&w);
	jw_begin_object(&w);
	jw_key_int(&w, "vpn_net_id", st->vpn_net_id);
	jw_key_int(&w, "applied_net_id", st->applied_net_id);
	jw_key_string(&w, "boot_id", boot);
	jw_end_object(&w);
	snprintf(path, sizeof path, "%s/%u", env->data_root, user);
	int failed = make_dirs(path, 0711);
	build_state_path(env, user, path, sizeof path);
	failed = failed || save_text_file(path, jw_line(&w), 0600);
	jw_free(&w);
	return failed;
}

long long apply_network_policy(const struct sys_env *env, const struct sys_ops *ops, unsigned user, const struct pc_features *f, long long vpn_net_id)
{
	struct net_state st;
	read_net_state(env, user, &st);
	st.vpn_net_id = vpn_net_id < 0 ? st.vpn_net_id : vpn_net_id;
	long long want = f->vpn_follow ? st.vpn_net_id : 0;
	/* Asked again with the same network the rules are added once more (netd may have restarted); a netd that
	 * says they exist already is no failure. Whatever the old network held is gone after the call. */
	if (ops->sync_vpn && (want || st.applied_net_id)) {
		int failed = ops->sync_vpn(env, user, st.applied_net_id, want);
		st.applied_net_id = !failed || want == st.applied_net_id ? want : 0;
	}
	save_net_state(env, user, &st);
	return st.applied_net_id;
}
