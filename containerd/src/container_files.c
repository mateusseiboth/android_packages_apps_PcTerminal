#define _GNU_SOURCE
#include "container_files.h"

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <string.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/fsuid.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "accounts.h"
#include "ids.h"
#include "mounts.h"
#include "sys_compat.h"
#include "util.h"

#define ACCOUNT_FILE_MAX (1 << 20)

static void build_path(const struct container_files *f, const char *rel, char *out, size_t cap)
{
	snprintf(out, cap, "%s/%s", f->root, rel);
}

/* Rewrites one account file through build; a missing file starts empty. */
static int rewrite(const struct container_files *f, const char *rel, unsigned mode, char *(*build)(const char *, const void *),
		   const void *arg)
{
	static char old[ACCOUNT_FILE_MAX];
	char path[PATH_MAX];
	build_path(f, rel, path, sizeof path);
	if (read_text_file(path, old, sizeof old))
		old[0] = 0;
	char *text = build(old, arg);
	int failed = !text || save_text_file(path, text, mode);
	free(text);
	return failed ? -1 : 0;
}

struct account {
	const char *user, *shell, *replaced;
};

static char *build_passwd_text(const char *old, const void *arg)
{
	const struct account *a = arg;
	return build_passwd(old, a->user, a->shell);
}

static char *build_group_text(const char *old, const void *arg) { return build_group(old, ((const struct account *)arg)->user); }

static char *build_shadow_text(const char *old, const void *arg)
{
	const struct account *a = arg;
	return build_shadow(old, a->user, a->replaced);
}

static char *build_antigravity_passwd_text(const char *old, const void *arg)
{
	const struct account *a = arg;
	return build_antigravity_passwd(old, a->user, a->shell);
}

static char *build_antigravity_group_text(const char *old, const void *arg)
{
	return build_antigravity_group(old, ((const struct account *)arg)->user);
}

static char *build_antigravity_shadow_text(const char *old, const void *arg)
{
	(void)arg;
	return build_antigravity_shadow(old);
}

static int write_account(const struct container_files *f)
{
	static char passwd[ACCOUNT_FILE_MAX];
	char path[PATH_MAX], replaced[64] = "";
	build_path(f, "etc/passwd", path, sizeof path);
	if (!read_text_file(path, passwd, sizeof passwd))
		find_user_with_uid(passwd, CONTAINER_USER_ID, replaced, sizeof replaced);
	build_path(f, "bin/bash", path, sizeof path);
	struct account a = { f->user, access(path, X_OK) ? "/bin/sh" : "/bin/bash", *replaced ? replaced : NULL };
	int failed = rewrite(f, "etc/passwd", 0644, build_passwd_text, &a) || rewrite(f, "etc/group", 0644, build_group_text, &a) ||
		     rewrite(f, "etc/shadow", 0600, build_shadow_text, &a);
	if (!failed && f->is_antigravity)
		failed = rewrite(f, "etc/passwd", 0644, build_antigravity_passwd_text, &a) ||
			 rewrite(f, "etc/group", 0644, build_antigravity_group_text, &a) ||
			 rewrite(f, "etc/shadow", 0600, build_antigravity_shadow_text, &a);
	return failed;
}

static void write_text(const struct container_files *f, const char *rel, const char *text, unsigned mode)
{
	char path[PATH_MAX];
	build_path(f, rel, path, sizeof path);
	save_text_file(path, text, mode);
}

static void write_sudo_rule(const struct container_files *f)
{
	char path[PATH_MAX], rule[256];
	build_path(f, "etc/sudoers.d", path, sizeof path);
	struct stat st;
	if (stat(path, &st) || !S_ISDIR(st.st_mode))
		return;
	if (f->is_antigravity && strcmp(f->user, ANTIGRAVITY_USER))
		snprintf(rule, sizeof rule, "%s ALL=(ALL:ALL) NOPASSWD: ALL\n%s ALL=(ALL:ALL) NOPASSWD: ALL\n", f->user, ANTIGRAVITY_USER);
	else
		snprintf(rule, sizeof rule, "%s ALL=(ALL:ALL) NOPASSWD: ALL\n", f->user);
	write_text(f, "etc/sudoers.d/pc-containerd", rule, 0440);
}

static void link_antigravity_home(const struct container_files *f)
{
	char dir[PATH_MAX], link_path[PATH_MAX];
	struct stat st;
	if (!f->is_antigravity || !strcmp(f->user, ANTIGRAVITY_USER))
		return;
	build_path(f, "home", dir, sizeof dir);
	make_dirs(dir, 0755);
	build_path(f, "home/" ANTIGRAVITY_USER, link_path, sizeof link_path);
	if (!lstat(link_path, &st)) {
		if (!S_ISLNK(st.st_mode))
			return;
		unlink(link_path);
	}
	if (symlink(f->user, link_path))
		return;
}

static int is_dir(const struct container_files *f, const char *rel)
{
	char path[PATH_MAX];
	struct stat st;
	build_path(f, rel, path, sizeof path);
	return !stat(path, &st) && S_ISDIR(st.st_mode);
}

/* No container has a login session (no logind), so polkit never takes the person for an active local user:
 * every action of Flatpak's system installation falls to auth_admin, which has no agent to ask, and
 * flatpak-system-helper answered "not allowed for user" to an appstream refresh, a remote update or an
 * install (#626: Bazaar showed a cached Flathub for good). The person already has sudo without a password
 * (write_sudo_rule), so their Flatpak actions are allowed as they are for an active desktop user; the parental
 * controls override keeps its own rule. polkit 0.106 and later read rules.d, older ones (0.105) the .pkla files. */
static const char POLKIT_RULE[] =
	"// pc-containerd writes this file at every start.\n"
	"polkit.addRule(function(action, subject) {\n"
	"    if (action.id.indexOf(\"org.freedesktop.Flatpak.\") === 0 &&\n"
	"        action.id !== \"org.freedesktop.Flatpak.override-parental-controls\" &&\n"
	"        subject.user === \"%s\")\n"
	"        return polkit.Result.YES;\n"
	"    return polkit.Result.NOT_HANDLED;\n"
	"});\n";

static const char POLKIT_PKLA[] =
	"[pc-containerd Flatpak]\n"
	"Identity=unix-user:%s\n"
	"Action=org.freedesktop.Flatpak.app-*;org.freedesktop.Flatpak.runtime-*;org.freedesktop.Flatpak.update-remote;"
	"org.freedesktop.Flatpak.modify-repo;org.freedesktop.Flatpak.install-bundle;org.freedesktop.Flatpak.configure*;"
	"org.freedesktop.Flatpak.appstream-update;org.freedesktop.Flatpak.metadata-update\n"
	"ResultAny=yes\n"
	"ResultInactive=yes\n"
	"ResultActive=yes\n";

/* Only where polkit is installed: Flatpak pulls it in, and a later install gets the rule at the next start. */
static void write_polkit_rule(const struct container_files *f)
{
	char text[1024];
	if (is_dir(f, "etc/polkit-1/rules.d")) {
		snprintf(text, sizeof text, POLKIT_RULE, f->user);
		write_text(f, "etc/polkit-1/rules.d/49-pc-containerd.rules", text, 0644);
	}
	if (is_dir(f, "etc/polkit-1/localauthority/50-local.d")) {
		snprintf(text, sizeof text, POLKIT_PKLA, f->user);
		write_text(f, "etc/polkit-1/localauthority/50-local.d/49-pc-containerd.pkla", text, 0644);
	}
}

/* /run/user is crossable by everyone; each /run/user/<uid> is its user's alone. */
static void make_runtime_dir(const struct container_files *f, unsigned uid)
{
	char parent[PATH_MAX], path[PATH_MAX + 16];
	snprintf(parent, sizeof parent, "%s/run/user", f->root);
	make_dirs(parent, 0755);
	chmod(parent, 0755);
	snprintf(path, sizeof path, "%s/%u", parent, uid);
	mkdir(path, 0700);
	chmod(path, 0700);
	if (chown(path, uid, uid))
		return; /* host trials map only uid 0 */
}

/* Everyone's, sticky: X11 programs and the session's xwayland-satellite put their sockets there. */
static const char *const SHARED_DIRS[] = { "tmp", "tmp/.X11-unix" };
/* Left by the last run of display :0 (the rootfs keeps /tmp); nothing runs yet at start. */
static const char *const STALE_DISPLAY_FILES[] = { "tmp/.X0-lock", "tmp/.X11-unix/X0" };

static void prepare_display(const struct container_files *f)
{
	char path[PATH_MAX];
	for (size_t i = 0; i < sizeof SHARED_DIRS / sizeof *SHARED_DIRS; i++) {
		build_path(f, SHARED_DIRS[i], path, sizeof path);
		mkdir(path, 01777);
		chmod(path, 01777);
	}
	for (size_t i = 0; i < sizeof STALE_DISPLAY_FILES / sizeof *STALE_DISPLAY_FILES; i++) {
		build_path(f, STALE_DISPLAY_FILES[i], path, sizeof path);
		unlink(path);
	}
}

/* The folders systemd-logind keeps its seats, sessions, users and machines in, empty: no container runs logind, and
 * WirePlumber 0.4.8 (Ubuntu 22.04, #794) quits at once when sd_login_monitor_new cannot watch them, leaving PipeWire
 * with no session manager (a Flatpak app plays nothing). With them there it finds the user offline and keeps running;
 * a systemd that runs logind fills them itself. */
static const char *const LOGIND_DIRS[] = { "run/systemd", "run/systemd/seats", "run/systemd/sessions", "run/systemd/users",
					   "run/systemd/machines" };

static void make_logind_dirs(const struct container_files *f)
{
	char path[PATH_MAX];
	for (size_t i = 0; i < sizeof LOGIND_DIRS / sizeof *LOGIND_DIRS; i++) {
		build_path(f, LOGIND_DIRS[i], path, sizeof path);
		mkdir(path, 0755);
		chmod(path, 0755);
	}
}

/* The system bus's socket folder (session.c), and where Flatpak installs the user's apps
 * (FLATPAK_USER_DIR, runtime.c): in the container, with the rest of its programs, rather than among the
 * person's files in their home. All of it the user's: parts left to root by a flatpak run as root (before root
 * lost FLATPAK_USER_DIR) failed every `flatpak --user` with "Permission denied" (#735). Only what someone else
 * owns is changed, so a start where all is right only reads the folders. */
static void make_service_dirs(const struct container_files *f)
{
	char path[PATH_MAX];
	build_path(f, "run/dbus", path, sizeof path);
	make_dirs(path, 0755);
	chmod(path, 0755);
	build_path(f, "var/lib/flatpak-user", path, sizeof path);
	make_dirs(path, 0755);
	if (chown_tree_at(AT_FDCWD, path, CONTAINER_USER_ID, CONTAINER_USER_ID) < 0)
		return; /* host trials map only uid 0 */
}

/* Android's fonts (mounts.c) for fontconfig: CJK, emoji and every script on any distro. Fontconfig picks them
 * where the distro's own fonts lack a glyph; the distro's choices for sans, serif and mono stay. */
static const char FONT_CONF[] =
	"<?xml version=\"1.0\"?>\n"
	"<!DOCTYPE fontconfig SYSTEM \"urn:fontconfig:fonts.dtd\">\n"
	"<!-- pc-containerd writes this file at every start: Android's fonts, read-only. -->\n"
	"<fontconfig>\n"
	"  <dir>" FONTS_ROOT "/system</dir>\n"
	"  <dir>" FONTS_ROOT "/product</dir>\n"
	"</fontconfig>\n";

/* Only where fontconfig is installed: a later install gets it at the next start. */
static void write_font_conf(const struct container_files *f)
{
	char path[PATH_MAX];
	struct stat st;
	build_path(f, "etc/fonts", path, sizeof path);
	if (stat(path, &st) || !S_ISDIR(st.st_mode))
		return;
	build_path(f, "etc/fonts/conf.d", path, sizeof path);
	if (!make_dirs(path, 0755))
		write_text(f, "etc/fonts/conf.d/99-pc-android-fonts.conf", FONT_CONF, 0644);
}

/* Ubuntu's apt packages of Firefox, Chromium and Thunderbird only install their snap, and snapd needs systemd, which no
 * container runs: with snapd pinned out, apt refuses them at once instead of failing halfway, as on Linux Mint. Written
 * where apt is (Debian and its family). The README and the install page point to Flatpak. */
static const char NO_SNAPD_PREFERENCE[] =
	"# pc-containerd writes this file at every start. snapd needs systemd, which this container does not run.\n"
	"# Firefox, Chromium and Thunderbird: flatpak install flathub org.mozilla.firefox (org.chromium.Chromium,\n"
	"# org.mozilla.Thunderbird), or Firefox from Mozilla's own apt repository.\n"
	"Package: snapd\n"
	"Pin: release a=*\n"
	"Pin-Priority: -10\n";

static void write_apt_preferences(const struct container_files *f)
{
	if (is_dir(f, "etc/apt/preferences.d"))
		write_text(f, "etc/apt/preferences.d/pc-no-snapd.pref", NO_SNAPD_PREFERENCE, 0644);
}

int write_container_files(const struct container_files *f)
{
	char text[512];
	int failed = write_account(f);
	write_sudo_rule(f);
	link_antigravity_home(f);
	write_polkit_rule(f);
	build_hosts(f->name, text, sizeof text);
	write_text(f, "etc/hosts", text, 0644);
	snprintf(text, sizeof text, "%s\n", f->name);
	write_text(f, "etc/hostname", text, 0644);
	if (f->resolv)
		write_text(f, "etc/resolv.conf", f->resolv, 0644);
	make_runtime_dir(f, 0);
	make_runtime_dir(f, CONTAINER_USER_ID);
	prepare_display(f);
	make_service_dirs(f);
	make_logind_dirs(f);
	write_font_conf(f);
	write_apt_preferences(f);
	return failed;
}

/* The person's home is Android's storage, whose folders have Android's names (Download, Movies), not the
 * XDG ones (Downloads, Videos) that browsers, file managers and file pickers go by. Pointing the XDG
 * folders at Android's makes a download in either world show up in the other. Desktop, Templates and
 * Public have no Android folder: $HOME is XDG's way to say "none", so nothing is made in the storage. */
static const char USER_DIRS[] =
	"XDG_DESKTOP_DIR=\"$HOME\"\n"
	"XDG_TEMPLATES_DIR=\"$HOME\"\n"
	"XDG_PUBLICSHARE_DIR=\"$HOME\"\n"
	"XDG_DOWNLOAD_DIR=\"$HOME/Download\"\n"
	"XDG_DOCUMENTS_DIR=\"$HOME/Documents\"\n"
	"XDG_MUSIC_DIR=\"$HOME/Music\"\n"
	"XDG_PICTURES_DIR=\"$HOME/Pictures\"\n"
	"XDG_VIDEOS_DIR=\"$HOME/Movies\"\n";

/* Written once: what the person (or the distro's xdg-user-dirs) already chose is kept. Made as the
 * container's user (fsuid): root is not mapped on the storage, the user is. */
void write_user_dirs(const struct container_files *f)
{
	char home[PATH_MAX], dir[PATH_MAX + 16], path[PATH_MAX + 48];
	struct stat st;
	snprintf(home, sizeof home, "%s/home/%s", f->root, f->user);
	snprintf(dir, sizeof dir, "%s/.config", home);
	snprintf(path, sizeof path, "%s/user-dirs.dirs", dir);
	if (stat(home, &st) || !S_ISDIR(st.st_mode) || !access(path, F_OK))
		return;
	int old_uid = setfsuid(CONTAINER_USER_ID), old_gid = setfsgid(CONTAINER_USER_ID);
	if (!make_dirs(dir, 0755) || !stat(dir, &st))
		save_text_file(path, USER_DIRS, 0644);
	setfsuid((uid_t)old_uid);
	setfsgid((gid_t)old_gid);
}

/* ---- window buttons --------------------------------------------------------------------- */

/* GTK apps draw their own title bar, and GNOME's default layout has only the close button. The compositor
 * handles minimize and maximize, so the apps get all three. What decides, from GTK's sources:
 *  - GTK 3 and GTK 4 (4.14 to 4.20 checked) on Wayland read `org.gnome.desktop.wm.preferences button-layout`
 *    from GSettings when that schema is installed, and it beats settings.ini (the Wayland backend answers
 *    gtk-decoration-layout at XSETTING priority, settings.ini is only at DEFAULT priority);
 *  - without the schema (and in GTK 4's development branch, whose Wayland backend reads it only through the
 *    settings portal that a container does not have) `gtk-decoration-layout` of settings.ini is what counts;
 *  - a value the person set in dconf wins over any default, and a settings.ini key they wrote is kept. */
#define LAYOUT_KEY "gtk-decoration-layout"
#define SCHEMAS_DIR "usr/share/glib-2.0/schemas"
#define SCHEMA_FILE "org.gnome.desktop.wm.preferences.gschema.xml"
#define OVERRIDE_FILE "99-pc-containers.gschema.override"
#define COMPILE_WAIT_MS 30000
#define COMPILE_STEP_MS 50

static const char LAYOUT_LINE[] = LAYOUT_KEY "=" BUTTON_LAYOUT "\n";
static const char GTK_DIRS[][12] = { "gtk-3.0", "gtk-4.0" };
static const char SCHEMA_OVERRIDE[] = "[org.gnome.desktop.wm.preferences]\nbutton-layout='" BUTTON_LAYOUT "'\n";
static const char *const COMPILERS[] = { "/usr/bin/glib-compile-schemas", "/bin/glib-compile-schemas", "/usr/local/bin/glib-compile-schemas" };

/* The settings.ini text already names the key (a comment line does not count). */
static int has_layout_key(const char *text)
{
	for (const char *line = text; line && *line; line = strchr(line, '\n'), line = line ? line + 1 : NULL) {
		const char *p = line + strspn(line, " \t");
		if (!strncmp(p, LAYOUT_KEY, sizeof LAYOUT_KEY - 1) && p[sizeof LAYOUT_KEY - 1 + strspn(p + sizeof LAYOUT_KEY - 1, " \t")] == '=')
			return 1;
	}
	return 0;
}

/* The file's text with the key under [Settings] (made when missing); the other lines stay as they are. */
static char *build_settings_ini(const char *old)
{
	size_t cap = strlen(old) + sizeof LAYOUT_LINE + 32;
	char *out = malloc(cap);
	const char *header = NULL;
	if (!out)
		return NULL;
	for (const char *line = old; line && *line && !header; line = strchr(line, '\n'), line = line ? line + 1 : NULL)
		header = !strncmp(line + strspn(line, " \t"), "[Settings]", 10) ? line : NULL;
	if (!header) {
		snprintf(out, cap, "%s%s[Settings]\n%s", old, *old && old[strlen(old) - 1] != '\n' ? "\n" : "", LAYOUT_LINE);
		return out;
	}
	const char *after = strchr(header, '\n');
	after = after ? after + 1 : header + strlen(header);
	snprintf(out, cap, "%.*s%s%s%s", (int)(after - old), old, after > old && after[-1] != '\n' ? "\n" : "", LAYOUT_LINE, after);
	return out;
}

static void write_gtk_settings(const struct container_files *f, const char *gtk_dir)
{
	static char old[1 << 16];
	char dir[PATH_MAX], path[PATH_MAX + 32];
	snprintf(dir, sizeof dir, "%s/home/%s/.config/%s", f->root, f->user, gtk_dir);
	snprintf(path, sizeof path, "%s/settings.ini", dir);
	if (read_text_file(path, old, sizeof old))
		old[0] = 0;
	if (has_layout_key(old) || make_dirs(dir, 0755))
		return;
	char *text = build_settings_ini(old);
	if (text)
		save_text_file(path, text, 0644);
	free(text);
}

/* Runs a program to its end for at most COMPILE_WAIT_MS, with nothing of the init's descriptors. */
static void run_and_wait(const char *program, char *const *argv)
{
	pid_t pid = fork();
	if (pid == 0) {
		int null = open("/dev/null", O_RDWR);
		for (int fd = 0; null >= 0 && fd < 3; fd++)
			dup2(null, fd);
		syscall(SYS_close_range, 3, ~0U, 0);
		execv(program, argv);
		_exit(127);
	}
	for (int waited = 0; pid > 0 && waited < COMPILE_WAIT_MS; waited += COMPILE_STEP_MS) {
		struct timespec step = { 0, COMPILE_STEP_MS * 1000 * 1000 };
		if (waitpid(pid, NULL, WNOHANG) == pid)
			return;
		nanosleep(&step, NULL);
	}
	if (pid > 0) {
		kill(pid, SIGKILL);
		waitpid(pid, NULL, 0);
	}
}

static void compile_schemas(const struct container_files *f)
{
	char dir[] = "/" SCHEMAS_DIR;
	char *argv[] = { "glib-compile-schemas", dir, NULL };
	if (*f->root)
		return; /* the host tests write below a folder and run nothing */
	for (size_t i = 0; i < sizeof COMPILERS / sizeof *COMPILERS; i++) {
		if (access(COMPILERS[i], X_OK))
			continue;
		run_and_wait(COMPILERS[i], argv);
		return;
	}
}

/* A schema default, not a user setting: what the person or GNOME Tweaks put in dconf is still what GSettings
 * returns. Written once, and only when the schema is there (the compiler rejects an override of a missing one);
 * it is compiled in, and every later schema install compiles it in again. */
static void write_schema_override(const struct container_files *f)
{
	char path[PATH_MAX];
	struct stat st;
	snprintf(path, sizeof path, "%s/" SCHEMAS_DIR "/" SCHEMA_FILE, f->root);
	if (stat(path, &st))
		return;
	snprintf(path, sizeof path, "%s/" SCHEMAS_DIR "/" OVERRIDE_FILE, f->root);
	if (!access(path, F_OK) || save_text_file(path, SCHEMA_OVERRIDE, 0644))
		return;
	compile_schemas(f);
}

#define SKEL_DEPTH_MAX 6

/* Copies the folder at fd into the new folder at to_fd, entries of any other kind than files and folders left out. */
static void copy_skel(int from_fd, int to_fd, int depth)
{
	DIR *d = depth < SKEL_DEPTH_MAX ? fdopendir(from_fd) : NULL;
	if (!d) {
		close(from_fd);
		return;
	}
	for (struct dirent *e; (e = readdir(d));) {
		struct stat st;
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || fstatat(from_fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW))
			continue;
		if (S_ISDIR(st.st_mode) && !mkdirat(to_fd, e->d_name, st.st_mode & 0777)) {
			int sub_from = openat(from_fd, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
			int sub_to = openat(to_fd, e->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
			if (sub_from >= 0 && sub_to >= 0)
				copy_skel(sub_from, sub_to, depth + 1);
			else if (sub_from >= 0)
				close(sub_from);
			if (sub_to >= 0)
				close(sub_to);
			continue;
		}
		int in = S_ISREG(st.st_mode) ? openat(from_fd, e->d_name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC) : -1;
		int out = in >= 0 ? openat(to_fd, e->d_name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, st.st_mode & 0777) : -1;
		char buf[8192];
		for (ssize_t n; in >= 0 && out >= 0 && (n = read(in, buf, sizeof buf)) > 0;)
			if (write(out, buf, (size_t)n) != n)
				break;
		if (in >= 0)
			close(in);
		if (out >= 0)
			close(out);
	}
	closedir(d); /* closes from_fd */
}

static int is_empty_dir(const char *path)
{
	DIR *d = opendir(path);
	int is_empty = d != NULL;
	for (struct dirent *e; d && (e = readdir(d));)
		is_empty = is_empty && (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."));
	if (d)
		closedir(d);
	return is_empty;
}

void seed_home(const struct container_files *f)
{
	char home[PATH_MAX], skel[PATH_MAX];
	snprintf(home, sizeof home, "%s/home/%s", f->root, f->user);
	snprintf(skel, sizeof skel, "%s/etc/skel", f->root);
	if (!is_empty_dir(home))
		return;
	int old_uid = setfsuid(CONTAINER_USER_ID), old_gid = setfsgid(CONTAINER_USER_ID);
	int from = open(skel, O_RDONLY | O_DIRECTORY | O_CLOEXEC), to = open(home, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (from >= 0 && to >= 0)
		copy_skel(from, to, 0);
	else if (from >= 0)
		close(from);
	if (to >= 0)
		close(to);
	setfsuid((uid_t)old_uid);
	setfsgid((gid_t)old_gid);
}

/* Written as the container's user (fsuid) for the settings.ini files, as root for the schema default. */
void write_button_layout(const struct container_files *f)
{
	char home[PATH_MAX];
	struct stat st;
	write_schema_override(f);
	snprintf(home, sizeof home, "%s/home/%s", f->root, f->user);
	if (stat(home, &st) || !S_ISDIR(st.st_mode))
		return;
	int old_uid = setfsuid(CONTAINER_USER_ID), old_gid = setfsgid(CONTAINER_USER_ID);
	for (size_t i = 0; i < sizeof GTK_DIRS / sizeof *GTK_DIRS; i++)
		write_gtk_settings(f, GTK_DIRS[i]);
	setfsuid((uid_t)old_uid);
	setfsgid((gid_t)old_gid);
}
