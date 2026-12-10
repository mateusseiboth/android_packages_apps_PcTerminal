#define _GNU_SOURCE
#include "switches.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "util.h"

#define VPN_FOLLOW "follow"
#define VPN_BYPASS "bypass"
#define FEATURES_TEXT_MAX 1024

void init_features(struct pc_features *f) { *f = (struct pc_features){ .gamepads = 1, .kvm = 1, .vpn_follow = 1, .screen_reader = 0 }; }

static int merge_flag(const struct json *j, const char *key, int *out)
{
	const struct json *m = json_find(j, key);
	if (!m)
		return 0;
	if (m->type != JSON_BOOL)
		return -1;
	*out = m->boolean;
	return 0;
}

static int merge_vpn(const struct json *j, struct pc_features *f)
{
	if (!json_find(j, "vpn"))
		return 0;
	const char *mode = json_string(j, "vpn");
	if (!mode || (strcmp(mode, VPN_FOLLOW) && strcmp(mode, VPN_BYPASS)))
		return -1;
	f->vpn_follow = !strcmp(mode, VPN_FOLLOW);
	return 0;
}

int merge_features(struct pc_features *f, const struct json *j)
{
	if (!j || j->type != JSON_OBJECT)
		return -1;
	return merge_flag(j, "gamepads", &f->gamepads) | merge_flag(j, "kvm", &f->kvm) | merge_flag(j, "screen_reader", &f->screen_reader) |
	       merge_vpn(j, f);
}

void read_features(const char *path, struct pc_features *f)
{
	static char text[FEATURES_TEXT_MAX];
	init_features(f);
	if (read_text_file(path, text, sizeof text))
		return;
	struct json *j = json_parse(text);
	struct pc_features read = *f;
	if (!merge_features(&read, j))
		*f = read;
	json_free(j);
}

int save_features(const char *path, const struct pc_features *f)
{
	struct jw w;
	jw_init(&w);
	jw_begin_object(&w);
	jw_key_bool(&w, "gamepads", f->gamepads);
	jw_key_bool(&w, "kvm", f->kvm);
	jw_key_bool(&w, "screen_reader", f->screen_reader);
	jw_key_string(&w, "vpn", f->vpn_follow ? VPN_FOLLOW : VPN_BYPASS);
	jw_end_object(&w);
	int failed = save_text_file(path, jw_line(&w), 0600);
	jw_free(&w);
	return failed;
}

void build_features_path(const struct sys_env *env, unsigned user, char *out, size_t cap)
{
	snprintf(out, cap, "%s/%u/" SWITCHES_FILE, env->data_root, user);
}

void read_user_features(const struct sys_env *env, unsigned user, struct pc_features *f)
{
	char path[PATH_MAX];
	build_features_path(env, user, path, sizeof path);
	read_features(path, f);
}
