/*
 * XDG Autostart in a container's session (README, "Autostart"): the entries list_autostart_in (desktop.h) keeps,
 * started once per container run by one shell script as the container's user, with the session's environment,
 * each detached, their output in the session's log. Desktop daemons whose place a piece of the session already
 * takes (session.c: sound, buses, portal, notifications, trays, X11) are left out, and so are screen lockers.
 */
#pragma once
#include <stddef.h>

#include "desktop.h"

/* The session's log in the container (inside its rootfs): PcWayland's pc-portal writes it and cuts it at 64 KiB
 * when it starts, the autostart entries and the apps started with exec's "log" append to it (an app's start cuts it
 * past 64 KiB too); Diagnostics collects it (base_logs). */
#define SESSION_LOG "var/tmp/pc-portal.log"

/* True when program (an Exec's argv[0], a path or a name) is a daemon of another desktop whose job a piece of the
 * session does, or a screen locker. */
int is_session_daemon(const char *program);
/* The script for `sh -c` that starts the entries, in their order, unless the mark in uid's runtime folder says this
 * run of the container already did; an entry that does not fit is left out. The length, -1 when not even the
 * start fits. */
int build_autostart_script(const struct desktop_app *apps, int count, unsigned uid, char *out, size_t cap);
