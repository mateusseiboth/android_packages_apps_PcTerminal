/* Pieces of starting and entering a container that need no machine. */
#include <string.h>

#include "check.h"
#include "runtime.h"

static void finds_who_owns_the_storage(void)
{
	const char *list = "com.android.shell 2000 0 /data/user_de/0/com.android.shell platform:privapp 3003\n"
			   "com.android.providers.media.module 10161 0 /data/user/0/x platform:privapp 1023,1015\n";
	CHECK(find_storage_uid(list, 10) == 1010161u);
	CHECK(find_storage_uid(list, 0) == 10161u);
	CHECK(find_storage_uid("com.google.android.providers.media.module 10200 0 /x default 1023\n", 11) == 1110200u);
	CHECK(find_storage_uid("other 10000 0 /x default none\n", 10) == 0);
}

static void builds_the_environment_with_overrides(void)
{
	struct exec_env e;
	struct env_input in = { "mateus", 1000, "/home/mateus", "/bin/bash", 1, NULL, 0, NULL, 0, 0 };
	const char *keys[] = { "LANG", "GDK_BACKEND" }, *values[] = { "pt_BR.UTF-8", "wayland" };
	CHECK(!build_exec_env(&e, &in, keys, values, 2));
	CHECK(e.count == 22);
	/* The X11 bundle last: a distro's own programs always come first. */
	CHECK_STR(e.vars[0], "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:/run/pc-x11/bin");
	CHECK_STR(e.vars[1], "HOME=/home/mateus");
	CHECK_STR(e.vars[5], "LANG=pt_BR.UTF-8");
	CHECK_STR(e.vars[6], "XDG_RUNTIME_DIR=/run/user/1000");
	CHECK_STR(e.vars[14], "FLATPAK_USER_DIR=/var/lib/flatpak-user");
	CHECK_STR(e.vars[15], "BROWSER=/run/pc-x11/bin/xdg-open");
	CHECK_STR(e.vars[16], "XDG_CURRENT_DESKTOP=CapivaOS");
	CHECK_STR(e.vars[17], "XDG_DATA_DIRS=/usr/local/share:/usr/share:/var/lib/flatpak-user/exports/share:"
			      "/var/lib/flatpak/exports/share:/run/pc-x11/share");
	CHECK_STR(e.vars[18], "XCURSOR_SIZE=24");
	CHECK_STR(e.vars[19], "QT_QPA_PLATFORMTHEME=gtk3");
	CHECK_STR(e.vars[20], "TERM=xterm-256color");
	CHECK_STR(e.vars[21], "GDK_BACKEND=wayland");
	CHECK(e.vars[22] == NULL);
	const char *bad[] = { "A=B" }, *v[] = { "x" };
	CHECK(build_exec_env(&e, &in, bad, v, 1)); /* '=' in a name */
	in.use_pty = 0;
	CHECK(!build_exec_env(&e, &in, NULL, NULL, 0) && e.count == 20);
	CHECK_STR(e.vars[5], "LANG=C.UTF-8");
	in.lang = "pt_BR.UTF-8"; /* Android's language, when the container has it */
	in.cursor_size = 48;
	CHECK(!build_exec_env(&e, &in, NULL, NULL, 0));
	CHECK_STR(e.vars[5], "LANG=pt_BR.UTF-8");
	CHECK_STR(e.vars[18], "XCURSOR_SIZE=48");
}

/* Fcitx5 installed (#734): Qt and X11 apps use it, GTK reaches it through Wayland's text-input; without it nothing. */
static void points_apps_at_fcitx5_when_it_is_there(void)
{
	struct exec_env e;
	struct env_input in = { "mateus", 1000, "/home/mateus", "/bin/bash", 0, NULL, 0, NULL, 0, 0 };
	CHECK(!build_exec_env(&e, &in, NULL, NULL, 0));
	int count = e.count;
	for (int i = 0; i < e.count; i++)
		CHECK(strncmp(e.vars[i], "QT_IM_MODULE=", 13) && strncmp(e.vars[i], "XMODIFIERS=", 11));
	in.has_fcitx5 = 1;
	CHECK(!build_exec_env(&e, &in, NULL, NULL, 0));
	CHECK(e.count == count + 2);
	CHECK_STR(e.vars[count], "QT_IM_MODULE=fcitx");
	CHECK_STR(e.vars[count + 1], "XMODIFIERS=@im=fcitx");
	for (int i = 0; i < e.count; i++)
		CHECK(strncmp(e.vars[i], "GTK_IM_MODULE=", 14));
}

/* Qt and GTK pick Wayland, X11 programs find xwayland-satellite, and the session's bus and sound. */
static void points_programs_at_the_session(void)
{
	struct exec_env e;
	struct env_input in = { "mateus", 1000, "/home/mateus", "/bin/bash", 0, NULL, 0, NULL, 0, 0 };
	const char *keys[] = { "DISPLAY", "QT_QPA_PLATFORM" }, *values[] = { ":1", "xcb" };
	CHECK(!build_exec_env(&e, &in, NULL, NULL, 0));
	CHECK_STR(e.vars[7], "WAYLAND_DISPLAY=/run/pc-wayland/wayland-0");
	CHECK_STR(e.vars[8], "XDG_SESSION_TYPE=wayland");
	CHECK_STR(e.vars[9], "QT_QPA_PLATFORM=wayland;xcb");
	CHECK_STR(e.vars[10], "DISPLAY=:0");
	CHECK_STR(e.vars[11], "DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus");
	CHECK_STR(e.vars[12], "PULSE_SERVER=unix:/run/user/1000/pulse/native");
	CHECK_STR(e.vars[13], "container=pc-containerd");
	in.uid = 0;
	CHECK(!build_exec_env(&e, &in, keys, values, 2));
	CHECK_STR(e.vars[9], "QT_QPA_PLATFORM=xcb"); /* the request's values win */
	CHECK_STR(e.vars[10], "DISPLAY=:1");
	CHECK_STR(e.vars[11], "DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/0/bus");
	CHECK(e.count == 20);
}

static int has_var(const struct exec_env *e, const char *prefix)
{
	for (int i = 0; i < e->count; i++)
		if (!strncmp(e->vars[i], prefix, strlen(prefix)))
			return 1;
	return 0;
}

/* #735: /var/lib/flatpak-user is the user's installation. Root's flatpak with it set (a root terminal's
 * `flatpak install`, or any command without --system) wrote root's files into it, and the user's flatpak then
 * failed with "Permission denied". Root keeps its own user installation, in /root. */
static void leaves_the_users_flatpak_to_the_user(void)
{
	struct exec_env e;
	struct env_input in = { "mateus", 1000, "/home/mateus", "/bin/bash", 0, NULL, 0, NULL, 0, 0 };
	CHECK(!build_exec_env(&e, &in, NULL, NULL, 0));
	CHECK(has_var(&e, "FLATPAK_USER_DIR=/var/lib/flatpak-user"));
	in.uid = 0;
	in.home = "/root";
	CHECK(!build_exec_env(&e, &in, NULL, NULL, 0));
	CHECK(!has_var(&e, "FLATPAK_USER_DIR="));
	CHECK(has_var(&e, "XDG_DATA_DIRS=/usr/local/share:/usr/share:/var/lib/flatpak-user/exports/share:"));
}

/* The screen reader switch on (#34): Qt, Chromium and Electron, and Firefox expose their windows to AT-SPI, where
 * Orca reads them. GTK does it by itself. Off, none of it is set. */
static void turns_on_accessibility_with_the_screen_reader(void)
{
	struct exec_env e;
	struct env_input in = { "mateus", 1000, "/home/mateus", "/bin/bash", 0, NULL, 0, NULL, 0, 0 };
	CHECK(!build_exec_env(&e, &in, NULL, NULL, 0));
	int count = e.count;
	CHECK(!has_var(&e, "QT_LINUX_ACCESSIBILITY_ALWAYS_ON="));
	CHECK(!has_var(&e, "ACCESSIBILITY_ENABLED="));
	in.has_screen_reader = 1;
	CHECK(!build_exec_env(&e, &in, NULL, NULL, 0));
	CHECK(e.count == count + 4);
	CHECK_STR(e.vars[count], "QT_ACCESSIBILITY=1");
	CHECK_STR(e.vars[count + 1], "QT_LINUX_ACCESSIBILITY_ALWAYS_ON=1");
	CHECK_STR(e.vars[count + 2], "ACCESSIBILITY_ENABLED=1");
	CHECK_STR(e.vars[count + 3], "GNOME_ACCESSIBILITY=1");
	CHECK(!has_var(&e, "NO_AT_BRIDGE="));
}

int main(void)
{
	RUN(finds_who_owns_the_storage);
	RUN(builds_the_environment_with_overrides);
	RUN(points_apps_at_fcitx5_when_it_is_there);
	RUN(points_programs_at_the_session);
	RUN(leaves_the_users_flatpak_to_the_user);
	RUN(turns_on_accessibility_with_the_screen_reader);
	return CHECK_DONE();
}
