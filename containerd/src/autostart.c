#define _GNU_SOURCE
#include "autostart.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Daemons of other desktops, by program name. Most carry OnlyShowIn for their desktop; these are the ones that may
 * not, and would fight a piece of the session (session.c) for its socket or bus name, or lock the screen. */
static const char *const SESSION_DAEMONS[] = {
	/* sound: the session's PipeWire, with wireplumber and pipewire-pulse */
	"pulseaudio", "start-pulseaudio-x11", "pipewire", "pipewire-pulse", "wireplumber",
	/* the session bus */
	"dbus-daemon", "dbus-launch", "dbus-broker", "dbus-broker-launch",
	/* notifications and trays: pc-notifications, pc-tray and pc-tray-x11 */
	"dunst", "mako", "notification-daemon", "snixembed", "xembedsniproxy",
	/* X11: xwayland-satellite */
	"Xwayland", "xwayland-satellite",
	/* screen lockers: Android locks the screen */
	"xscreensaver", "light-locker", "xss-lock",
};

/* Name prefixes: xdg-desktop-portal is started by D-Bus, with the bundle's backends only (runtime.c). */
static const char *const SESSION_DAEMON_PREFIXES[] = { "xdg-desktop-portal" };

int is_session_daemon(const char *program)
{
	const char *slash = strrchr(program, '/');
	const char *name = slash ? slash + 1 : program;
	for (size_t i = 0; i < sizeof SESSION_DAEMONS / sizeof *SESSION_DAEMONS; i++)
		if (!strcmp(name, SESSION_DAEMONS[i]))
			return 1;
	for (size_t i = 0; i < sizeof SESSION_DAEMON_PREFIXES / sizeof *SESSION_DAEMON_PREFIXES; i++)
		if (!strncmp(name, SESSION_DAEMON_PREFIXES[i], strlen(SESSION_DAEMON_PREFIXES[i])))
			return 1;
	return 0;
}

/* The start of the script. The mark is made with noclobber (O_EXCL) in the runtime folder, on the tmpfs /run of
 * this run of the container: one script wins, the next start of the container runs them again. true, not ':',
 * whose failed redirection would end the shell. The entries wait (at most 15 s) for the session bus and X11, which
 * the session's pieces started a moment ago. A background list ignores SIGINT and SIGQUIT (no job control), which
 * an app of a desktop session never gets from a terminal anyway. */
static const char SCRIPT_START[] =
	"set -C\n"
	"true >/run/user/%u/pc-autostart.started 2>/dev/null || exit 0\n"
	"set +C\n"
	"true >>/" SESSION_LOG " 2>/dev/null && exec >>/" SESSION_LOG " 2>&1\n"
	"i=0\n"
	"while [ $i -lt 15 ] && ! { [ -S /run/user/%u/bus ] && [ -S /tmp/.X11-unix/X0 ]; }; do sleep 1; i=$((i + 1)); done\n"
	"echo \"pc-autostart: session started $(date '+%%F %%T' 2>/dev/null)\"\n"
	"start() { id=$1 dir=$2; shift 2; echo \"pc-autostart: $id: $*\"; ( cd \"${dir:-$HOME}\" 2>/dev/null; exec \"$@\" ) & }\n"
	"skip() { echo \"pc-autostart: $1: left out, the session runs its own\"; }\n";

struct script {
	char *out;
	size_t cap;
	size_t used;
	int is_full; /* the line being written did not fit */
};

static void put(struct script *s, const char *format, ...)
{
	va_list ap;
	size_t room = s->cap - s->used;
	va_start(ap, format);
	int n = s->is_full ? -1 : vsnprintf(s->out + s->used, room, format, ap);
	va_end(ap);
	s->is_full = n < 0 || (size_t)n >= room;
	s->used += s->is_full ? 0 : (size_t)n;
}

/* A word in single quotes: each ' inside becomes '\''. */
static void put_word(struct script *s, const char *word)
{
	put(s, " '");
	for (const char *p = word; *p;) {
		size_t len = strcspn(p, "'");
		put(s, "%.*s", (int)len, p);
		p += len;
		if (*p != '\'')
			continue;
		put(s, "'\\''");
		p++;
	}
	put(s, "'");
}

/* start <id> <Path> <argv...>, or skip <id> for a daemon the session runs its own of. */
static void put_entry(struct script *s, const struct desktop_app *app)
{
	if (is_session_daemon(app->argv.argv[0])) {
		put(s, "skip");
		put_word(s, app->id);
		put(s, "\n");
		return;
	}
	put(s, "start");
	put_word(s, app->id);
	put_word(s, app->path);
	for (int i = 0; i < app->argv.argc; i++)
		put_word(s, app->argv.argv[i]);
	put(s, "\n");
}

int build_autostart_script(const struct desktop_app *apps, int count, unsigned uid, char *out, size_t cap)
{
	struct script s = { out, cap, 0, 0 };
	put(&s, SCRIPT_START, uid, uid);
	if (s.is_full)
		return -1;
	for (int i = 0; i < count; i++) {
		size_t line = s.used;
		put_entry(&s, &apps[i]);
		/* An entry that does not fit is cut off whole, not run half written. */
		s.used = s.is_full ? line : s.used;
		s.out[s.used] = 0;
		s.is_full = 0;
	}
	return (int)s.used;
}
