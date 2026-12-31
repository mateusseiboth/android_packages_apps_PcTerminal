#define _GNU_SOURCE
#include "runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ids.h"

#define DEFAULT_CURSOR_SIZE 24

/* MediaProvider's package, AOSP's or the Google build of the module. */
static const char *const MEDIA_PACKAGES[] = { "com.android.providers.media.module", "com.google.android.providers.media.module" };

static int is_media_package(const char *line, size_t len)
{
	for (size_t i = 0; i < sizeof MEDIA_PACKAGES / sizeof *MEDIA_PACKAGES; i++) {
		size_t n = strlen(MEDIA_PACKAGES[i]);
		if (len > n && !strncmp(line, MEDIA_PACKAGES[i], n) && line[n] == ' ')
			return 1;
	}
	return 0;
}

unsigned find_storage_uid(const char *packages_list, unsigned user)
{
	for (const char *p = packages_list; *p;) {
		size_t len = strcspn(p, "\n");
		if (is_media_package(p, len)) {
			unsigned app_id = (unsigned)strtoul(p + strcspn(p, " "), NULL, 10);
			return app_id ? user * AID_USER_OFFSET + app_id : 0;
		}
		p += len + (p[len] == '\n');
	}
	return 0;
}

struct env_builder {
	struct exec_env *e;
	size_t used;
};

static int find_var(const struct exec_env *e, const char *key)
{
	size_t len = strlen(key);
	for (int i = 0; i < e->count; i++)
		if (!strncmp(e->vars[i], key, len) && e->vars[i][len] == '=')
			return i;
	return -1;
}

static int set_var(struct env_builder *b, const char *key, const char *value)
{
	size_t need = strlen(key) + strlen(value) + 2;
	int at = find_var(b->e, key);
	if (!*key || strchr(key, '=') || b->used + need > sizeof b->e->buf || (at < 0 && b->e->count == EXEC_ENV_MAX))
		return -1;
	char *var = b->e->buf + b->used;
	snprintf(var, need, "%s=%s", key, value);
	b->used += need;
	if (at < 0)
		at = b->e->count++;
	b->e->vars[at] = var;
	b->e->vars[b->e->count] = NULL;
	return 0;
}

int build_exec_env(struct exec_env *e, const struct env_input *in, const char *const *keys, const char *const *values, int count)
{
	char runtime_dir[32], bus[64], pulse[64], cursor_size[16];
	struct env_builder b = { e, 0 };
	e->count = 0;
	e->vars[0] = NULL;
	snprintf(runtime_dir, sizeof runtime_dir, "/run/user/%u", in->uid);
	snprintf(bus, sizeof bus, "unix:path=%s/bus", runtime_dir);
	snprintf(pulse, sizeof pulse, "unix:%s/pulse/native", runtime_dir);
	snprintf(cursor_size, sizeof cursor_size, "%d", in->cursor_size > 0 ? in->cursor_size : DEFAULT_CURSOR_SIZE);
	const char *const DEFAULTS[][2] = {
		/* The X11 bundle last: a distro's own programs always come first. */
		{ "PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:/run/pc-x11/bin" },
		{ "HOME", in->home },
		{ "USER", in->user },
		{ "LOGNAME", in->user },
		{ "SHELL", in->shell },
		{ "LANG", in->lang && *in->lang ? in->lang : "C.UTF-8" },
		{ "XDG_RUNTIME_DIR", runtime_dir },
		{ "WAYLAND_DISPLAY", "/run/pc-wayland/wayland-0" },
		/* Without it Qt 6 tries X11 first. */
		{ "XDG_SESSION_TYPE", "wayland" },
		{ "QT_QPA_PLATFORM", "wayland;xcb" },
		/* The session the daemon starts inside (README, "Session"). */
		{ "DISPLAY", ":0" },
		{ "DBUS_SESSION_BUS_ADDRESS", bus },
		{ "PULSE_SERVER", pulse },
		{ "container", "pc-containerd" },
		/* flatpak --user installs in the container, where the menu finds its apps (container_files.c). The
		 * user's alone: root's flatpak with it set wrote root's files there, and the user's then failed
		 * with "Permission denied" (#735). Root keeps its own user installation in its home. */
		{ "FLATPAK_USER_DIR", in->uid ? "/var/lib/flatpak-user" : NULL },
		/* Links and files go to Android when no Linux app takes them: the distro's xdg-open (xdg-utils)
		 * and Python's webbrowser fall back to $BROWSER, the bundle's xdg-open (PcWayland/x11). */
		{ "BROWSER", "/run/pc-x11/bin/xdg-open" },
		/* Android's settings (README, "Android's settings"): the desktop's name, the bundle's and Flatpak's data
		 * after the distro's, X11 cursors as large as Android's pointer, Qt following GTK's dark mode. */
		{ "XDG_CURRENT_DESKTOP", "CapivaOS" },
		{ "XDG_DATA_DIRS", "/usr/local/share:/usr/share:/var/lib/flatpak-user/exports/share:/var/lib/flatpak/exports/share:/run/pc-x11/share" },
		/* The distro's xdg-desktop-portal takes its backends and portals.conf from the bundle only: PcWayland's
		 * pc-portal, and gnome-keyring for secrets (README, "Session"). */
		{ "XDG_DESKTOP_PORTAL_DIR", "/run/pc-x11/share/xdg-desktop-portal/portals" },
		/* Where Android's files are: the home, or /mnt/android in a container with its own home. The bundle's
		 * xdg-open and the portal send paths of this folder to Android. */
		{ "PC_STORAGE", in->storage && *in->storage ? in->storage : in->home },
		{ "XCURSOR_SIZE", cursor_size },
		{ "QT_QPA_PLATFORMTHEME", "gtk3" },
	};
	/* Fcitx5 installed (#734): the session starts it (session.c, "input-method"). GTK 3 and 4 reach it through
	 * Wayland's text-input, which PcWayland hands to its Wayland frontend, so GTK_IM_MODULE stays unset; Qt 5 has
	 * no text-input of that version and Qt 6 not always, so Qt goes through Fcitx5's own module; X11 apps through
	 * XIM. Without Fcitx5 none of these is set and the apps keep Android's keyboard. */
	const char *const INPUT_METHOD[][2] = {
		{ "QT_IM_MODULE", "fcitx" },
		{ "XMODIFIERS", "@im=fcitx" },
	};
	/* The screen reader on (#34, session.c "screen-reader"): Qt 5 and 6, Chromium and Electron, and Firefox expose their
	 * windows to AT-SPI only when they are told a screen reader runs; GTK 3 and 4 always do. Off, none is set. */
	const char *const SCREEN_READER[][2] = {
		{ "QT_ACCESSIBILITY", "1" },
		{ "QT_LINUX_ACCESSIBILITY_ALWAYS_ON", "1" },
		{ "ACCESSIBILITY_ENABLED", "1" },
		{ "GNOME_ACCESSIBILITY", "1" },
	};
	int failed = 0;
	for (size_t i = 0; i < sizeof DEFAULTS / sizeof *DEFAULTS; i++)
		failed |= DEFAULTS[i][1] && set_var(&b, DEFAULTS[i][0], DEFAULTS[i][1]);
	for (size_t i = 0; in->has_fcitx5 && i < sizeof INPUT_METHOD / sizeof *INPUT_METHOD; i++)
		failed |= set_var(&b, INPUT_METHOD[i][0], INPUT_METHOD[i][1]);
	for (size_t i = 0; in->has_screen_reader && i < sizeof SCREEN_READER / sizeof *SCREEN_READER; i++)
		failed |= set_var(&b, SCREEN_READER[i][0], SCREEN_READER[i][1]);
	if (in->use_pty)
		failed |= set_var(&b, "TERM", "xterm-256color");
	for (int i = 0; i < count; i++)
		failed |= set_var(&b, keys[i], values[i]);
	return failed ? -1 : 0;
}
