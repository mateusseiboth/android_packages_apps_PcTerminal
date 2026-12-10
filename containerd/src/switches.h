/*
 * What the person switched on for the containers of one Android user (README, "Gamepads, KVM and the VPN"): the
 * host's game controllers, /dev/kvm, and whether the containers' traffic follows Android's VPN. The Terminal app
 * sends them with "features" (PROTOCOL.md); the daemon keeps them in <data_root>/<user>/features.json and the
 * watcher reads the file at every sync. Every member defaults to on but the screen reader.
 */
#pragma once
#include "json.h"
#include "sysops.h"

#define SWITCHES_FILE "features.json"

struct pc_features {
	int gamepads;   /* the host's game controllers (evdev and joystick nodes) in running containers */
	int kvm;        /* /dev/kvm when the host has it */
	int vpn_follow; /* the containers' traffic goes through Android's active VPN; 0 bypasses it */
	int screen_reader; /* Orca starts with every container's session; off by default, the one switch that is */
};

void init_features(struct pc_features *f);
/* Takes the members j has over f; -1 (f may be half changed) when one is not valid. */
int merge_features(struct pc_features *f, const struct json *j);
/* A missing or broken file leaves f as init_features made it. */
void read_features(const char *path, struct pc_features *f);
int save_features(const char *path, const struct pc_features *f);
/* <data_root>/<user>/features.json */
void read_user_features(const struct sys_env *env, unsigned user, struct pc_features *f);
void build_features_path(const struct sys_env *env, unsigned user, char *out, size_t cap);
