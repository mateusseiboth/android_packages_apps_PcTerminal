/*
 * Host devices that follow the person's switches into running containers (README, "Gamepads, KVM and the VPN"):
 * the game controllers' /dev/input/eventN and /dev/input/jsN, and /dev/kvm. They are attached like the USB
 * nodes (sysops.h, sync_nodes: an id-mapped clone of the node, so the container's user owns it), appear and
 * disappear with the host's devices, and go away when the switch is turned off.
 */
#pragma once
#include "devices.h"
#include "switches.h"

/* Whether a sysfs "capabilities/key" text (hexadecimal words, the highest first) has the key or button bit. */
int has_key_bit(const char *caps, unsigned bit);
/* The keys of a game controller: any button of BTN_JOYSTICK (0x120) to BTN_GAMEPAD's end (0x13f). */
int is_gamepad_keys(const char *caps);
/* "/dev/input/event5", "/dev/input/js0" and "/dev/kvm". */
int is_host_node(const char *path);

/* The nodes of the game controllers the host has now (events and joystick), as paths inside the container. */
int list_gamepad_nodes(const struct sys_env *env, struct node_set *out);
int has_host_kvm(const struct sys_env *env);
/* The nodes this module attaches, in a mountinfo text. */
void read_host_node_mounts(const char *mountinfo, struct node_set *out);

/* Brings the controllers and /dev/kvm of one running container up to date with the switches and the host. */
void sync_host_devices(const struct sys_env *env, const struct sys_ops *ops, int init_pid, unsigned id_base, const struct pc_features *f);
