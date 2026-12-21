/*
 * The person's session inside a running container (README, "Session"): a D-Bus session bus, X11 through
 * xwayland-satellite and PipeWire, whose default sink is the compositor's pipe /run/pc-wayland/audio-out.
 * Each piece runs as the container's user, started with exec_in, so it lands in the container's pid
 * namespace: the container's init adopts and reaps it, and it ends with the container. A piece starts only
 * when its programs are in the rootfs and it is not running yet, so the daemon calls start_session at every
 * start and exec and only what is missing starts.
 */
#pragma once

#include "desktop.h"
#include "settings.h"
#include "sysops.h"

struct session_target {
	const struct sys_env *env;
	const struct sys_ops *ops;
	int root_fd;            /* the container's rootfs, opened by the daemon */
	const char *cgroup_dir; /* the container's group, to see what runs */
	int init_pid;           /* host pid of the container's init */
	unsigned id_base;       /* host id of container id 0: owner of the files written */
	char *const *envp;      /* the user's exec environment (runtime.h) */
	const char *home;
	const char *name;       /* the container's name: its sound pipes (audio.h) */
	const struct pc_settings *settings; /* Android's (settings.h), or NULL */
	const char *distro;     /* the container's distribution (basepkgs.h), or NULL */
};

/* The number of pieces started. Missing programs and failed starts are skipped, never an error. */
int start_session(const struct session_target *t);
/* The XDG Autostart entries (autostart.h) of the container's user and its distro, places being the rootfs and the
 * home as the menu reads them: once per run of the container, as the user with the exec environment, after the
 * session bus and X11 are up. Call it after start_session when the container has just started. */
void run_autostart(const struct session_target *t, const struct app_places *places);
/* Android's time zone in /etc/localtime, and dark mode, the accent and the pointer size in GSettings (as the
 * container's user): at a container's start and when the settings change. The language goes in LANG and the
 * locale piece above. */
void apply_settings(const struct session_target *t);
/* Sound and graphics packages (basepkgs.h) installed now, as the container's root, waiting for the end (at most half
 * an hour). 0 when they are in or the distribution has none; when they could not be installed, the script's BASE_FAIL_*
 * code (basepkgs.h: no network, an old keyring, a refused install), else -1. Run it without the rootfs lock: it takes
 * minutes. */
int install_base_packages(const struct session_target *t);
/* Marks a new container: its next starts retry the install until it works (basepkgs.h, BASE_TODO). */
void mark_base_packages(const struct session_target *t);
