#define _GNU_SOURCE
#include "session.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "audio.h"
#include "autostart.h"
#include "basepkgs.h"
#include "cgroup.h"
#include "ids.h"
#include "inroot.h"
#include "settings.h"
#include "switches.h"

#define NEEDS_MAX 3
#define RUNS_AS_MAX 4
#define ARGS_MAX 12
#define PROGRAM_PATH_MAX 128
#define PROGRAMS_TEXT_MAX (1 << 16)
#define AUDIO_CONF_DIR "etc/pipewire/pipewire.conf.d"
#define AUDIO_CONF AUDIO_CONF_DIR "/pc-android.conf"
#define SCRIPT_MAX 8192
/* The autostart script (autostart.h): one argument of sh -c, far below the kernel's 128 KiB for one. */
#define AUTOSTART_SCRIPT_MAX 65536
/* A run that waits gives up on its own after this long; the script goes on in the container. */
#define BASE_WAIT_SECONDS 1800
/* Where the X11 bundle is mounted in every container (mounts.c). */
#define BUNDLE_ROOT "/run/pc-x11"

/* Where a program's name is looked up in the rootfs, as the PATH of the exec environment would. */
static const char *const PROGRAM_DIRS[] = { "usr/local/bin", "usr/bin", "bin", "usr/sbin", "sbin" };

/* An executable file of that name, as an absolute path inside the container; -1 when there is none. */
static int find_program(int root, const char *name, char *out, size_t cap)
{
	char rel[PATH_MAX];
	struct stat st;
	for (size_t i = 0; i < sizeof PROGRAM_DIRS / sizeof *PROGRAM_DIRS; i++) {
		snprintf(rel, sizeof rel, "%s/%s", PROGRAM_DIRS[i], name);
		int fd = open_in_root(root, rel, O_PATH, 0);
		int is_program = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && (st.st_mode & 0111);
		if (fd >= 0)
			close(fd);
		if (is_program) {
			snprintf(out, cap, "/%s", rel);
			return 0;
		}
	}
	return -1;
}

/* ---- commands ----------------------------------------------------------------------------- */

struct command {
	char *argv[ARGS_MAX + 1];
	int count;
	char text[SCRIPT_MAX + 1024];
	size_t used;
	const struct session_target *t; /* for builders that need the container's settings */
};

static void add_arg(struct command *c, const char *format, ...)
{
	va_list ap;
	char *arg = c->text + c->used;
	va_start(ap, format);
	int n = vsnprintf(arg, sizeof c->text - c->used, format, ap);
	va_end(ap);
	if (n < 0 || c->used + (size_t)n + 1 > sizeof c->text || c->count == ARGS_MAX)
		return;
	c->used += (size_t)n + 1;
	c->argv[c->count++] = arg;
	c->argv[c->count] = NULL;
}

typedef char program_paths[NEEDS_MAX][PROGRAM_PATH_MAX];

static void build_dbus_daemon(struct command *c, program_paths paths)
{
	add_arg(c, "%s", paths[0]);
	add_arg(c, "--session");
	add_arg(c, "--address=unix:path=/run/user/%u/bus", CONTAINER_USER_ID);
	add_arg(c, "--nofork");
}

/* The bundle's dbus-daemon reads its own session.conf: the distro may have none. --config-file alone, as
 * --session would also ask for the distro's file and dbus-daemon refuses both. */
static void build_bundle_dbus_daemon(struct command *c, program_paths paths)
{
	add_arg(c, "%s", paths[0]);
	add_arg(c, "--config-file=%s/share/dbus-1/session.conf", BUNDLE_ROOT);
	add_arg(c, "--address=unix:path=/run/user/%u/bus", CONTAINER_USER_ID);
	add_arg(c, "--nofork");
}

/* The bundle's system bus for every distro (no container runs systemd, which starts the distro's): Flatpak
 * installs nothing without one. */
static void build_system_bus(struct command *c, program_paths paths)
{
	add_arg(c, "%s", paths[0]);
	add_arg(c, "--config-file=%s/share/dbus-1/system.conf", BUNDLE_ROOT);
	add_arg(c, "--nopidfile");
	add_arg(c, "--nofork");
}

/* Flatpak's system repository, empty: without it every flatpak command of the user fails, even with the
 * user's own installation (FLATPAK_USER_DIR, runtime.c). Only root makes it; once, at the first start
 * after Flatpak is installed. */
static void build_flatpak_repo(struct command *c, program_paths paths)
{
	add_arg(c, "%s", paths[0]);
	add_arg(c, "remotes");
	add_arg(c, "--system");
}

static int has_flatpak_repo(const struct session_target *t)
{
	int fd = open_in_root(t->root_fd, "var/lib/flatpak/repo/config", O_PATH, 0);
	if (fd >= 0)
		close(fd);
	return fd >= 0;
}

/* The user's own Flatpak installation (FLATPAK_USER_DIR, runtime.c) starts with no remote, and a system one is
 * out of reach (no polkit, no flatpak-system-helper: only root writes it). Without a remote of the user's,
 * `flatpak install flathub <app>` has nowhere to install but the system, which asks for root. With Flathub in
 * the user's installation, flatpak finds the remote there and installs and runs apps with no sudo. As the user,
 * once: it needs the network, so a start offline tries again at the next one. */
static void build_flatpak_user_remote(struct command *c, program_paths paths)
{
	add_arg(c, "%s", paths[0]);
	add_arg(c, "remote-add");
	add_arg(c, "--user");
	add_arg(c, "--if-not-exists");
	add_arg(c, "flathub");
	add_arg(c, "https://dl.flathub.org/repo/flathub.flatpakrepo");
}

/* Any remote of the user's installation: a person who removed Flathub keeps it removed. A failed first try may
 * leave the repository without a remote, so the repository alone is not the sign. */
static int has_flatpak_user_remote(const struct session_target *t)
{
	char config[4096] = "";
	int fd = open_in_root(t->root_fd, "var/lib/flatpak-user/repo/config", O_RDONLY | O_CLOEXEC, 0);
	if (fd < 0)
		return 0;
	ssize_t n = read(fd, config, sizeof config - 1);
	close(fd);
	return n > 0 && strstr(config, "[remote \"") != NULL;
}

/* The Android user's language, when the distro's glibc has its sources but not the locale (Debian and Arch
 * make only what /etc/locale.gen asks for). Until it is made, programs get C.UTF-8 (settings.c). */
static void build_locale(struct command *c, program_paths paths)
{
	const char *locale = c->t->settings->locale;
	add_arg(c, "%s", paths[0]);
	add_arg(c, "-i");
	add_arg(c, "%s", locale);
	add_arg(c, "-f");
	add_arg(c, "UTF-8");
	add_arg(c, "%s.UTF-8", locale);
}

static int has_wanted_locale(const struct session_target *t)
{
	const char *locale = t->settings ? t->settings->locale : "";
	return !*locale || has_locale(t->root_fd, locale) || !has_locale_source(t->root_fd, locale);
}

/* Arch ships its keyring uninitialized: until `pacman-key --init` and `--populate` ran, every `pacman -S` fails
 * on the signatures ("keyring is not writable", "required key missing"). Only root makes it, once, in its own
 * home (the user's HOME of the session environment is Android's storage) and with the keyring folder private
 * (gpg refuses a homedir others can read). The lock keeps a second start from running it twice while the first
 * still waits for entropy. */
static const char KEYRING_SCRIPT[] =
	"exec 9>/run/pc-pacman-keyring.lock\n"
	"command -v flock >/dev/null 2>&1 && { flock -n 9 || exit 0; }\n"
	"export HOME=/root GNUPGHOME=/etc/pacman.d/gnupg\n"
	"mkdir -p -m 700 \"$GNUPGHOME\" && chmod 700 \"$GNUPGHOME\" || exit 1\n"
	"pacman-key --init && pacman-key --populate\n";

static void build_pacman_keyring(struct command *c, program_paths paths)
{
	add_arg(c, "%s", paths[0]);
	add_arg(c, "-c");
	add_arg(c, "%s", KEYRING_SCRIPT);
}

static int has_file(const struct session_target *t, const char *rel)
{
	int fd = open_in_root(t->root_fd, rel, O_PATH, 0);
	if (fd >= 0)
		close(fd);
	return fd >= 0;
}

/* The keyring is made when its trust database and a public keyring exist (gpg 2.1 and later: pubring.kbx). */
static int has_pacman_keyring(const struct session_target *t)
{
	return has_file(t, "etc/pacman.d/gnupg/trustdb.gpg") &&
	       (has_file(t, "etc/pacman.d/gnupg/pubring.kbx") || has_file(t, "etc/pacman.d/gnupg/pubring.gpg"));
}

/* Sound and graphics (basepkgs.h): in the background, at the start of a container made with them pending. */
static void build_base_packages(struct command *c, program_paths paths)
{
	char script[SCRIPT_MAX];
	if (build_base_script(find_base_profile(c->t->distro), 0, script, sizeof script))
		return;
	add_arg(c, "%s", paths[0]);
	add_arg(c, "-c");
	add_arg(c, "%s", script);
}

/* Done when nothing is pending, or the distribution has no packages in basepkgs.c. A container made before the
 * packages were installed at creation has no pending file: it is never changed by itself (the manager's action
 * installs them). */
static int has_base_packages(const struct session_target *t)
{
	return !find_base_profile(t->distro) || !has_file(t, BASE_TODO);
}

static void build_satellite(struct command *c, program_paths paths)
{
	add_arg(c, "%s", paths[0]);
	add_arg(c, ":0");
}

/* The tray icons of the container's apps (PcWayland's x11/pc-tray and x11/pc-tray-x11): each waits for the
 * compositor, and for the session bus or the X server. */
static void build_tray(struct command *c, program_paths paths) { add_arg(c, "%s", paths[0]); }

static void build_pipewire(struct command *c, program_paths paths) { add_arg(c, "%s", paths[0]); }

/* ---- notifications (PcWayland's x11/pc-notifications) ---------------------------------------- */

/* The session bus's org.freedesktop.Notifications, shown in Android through the compositor's bridge
 * (/run/pc-wayland/bridge); it waits for the bus, and for the compositor. */
static void build_notifications(struct command *c, program_paths paths) { add_arg(c, "%s", paths[0]); }

/* ---- the portal (PcWayland's x11/pc-portal) ------------------------------------------------- */

/* The xdg-desktop-portal backend of the session (org.freedesktop.impl.portal.desktop.capivaos): file
 * picker, screenshots, printing, inhibit and Android's look through the compositor's bridge. */
static void build_portal(struct command *c, program_paths paths) { add_arg(c, "%s", paths[0]); }

/* ---- the screen reader ------------------------------------------------------------------------ */

/* Orca, when the person asked for a screen reader with the session (features, PROTOCOL.md). It gets its keys from
 * PcWayland's org.freedesktop.a11y.KeyboardMonitor (x11/pc-a11y, started by D-Bus when Orca asks for it). */
static void build_screen_reader(struct command *c, program_paths paths) { add_arg(c, "%s", paths[0]); }

static int is_screen_reader_off(const struct session_target *t)
{
	struct pc_features f;
	unsigned user = (t->id_base - HOST_ID_START) / AID_USER_OFFSET;
	read_user_features(t->env, user, &f);
	return !f.screen_reader;
}

/* ---- PipeWire's Android sink ---------------------------------------------------------------- */

/* Started by PipeWire itself once its socket listens: no systemd orders them here. */
static const char *const AUDIO_HELPERS[] = { "wireplumber", "pipewire-pulse" };

/* The container's own pipes (audio.h): the compositor plays each container on an AudioTrack of its own, so
 * Android mixes them, and records the microphone only while the source reads (a Linux app captures). */
static const char AUDIO_MODULES[] =
	"# pc-containerd writes this file before it starts PipeWire (README, \"Session\").\n"
	"# The default sink and source are the compositor's pipes: Android plays and records them.\n"
	"context.modules = [\n"
	"    {   name = libpipewire-module-pipe-tunnel\n"
	"        args = {\n"
	"            tunnel.mode = sink\n"
	"            pipe.filename = \"%s/%s" AUDIO_OUT_SUFFIX "\"\n"
	"            audio.format = S16LE\n"
	"            audio.rate = 48000\n"
	"            audio.channels = 2\n"
	"            audio.position = [ FL FR ]\n"
	"            node.name = android\n"
	"            stream.props = {\n"
	"                node.description = \"Android\"\n"
	"                priority.session = 3000\n"
	"            }\n"
	"        }\n"
	"        flags = [ nofail ]\n"
	"    }\n"
	"    {   name = libpipewire-module-pipe-tunnel\n"
	"        args = {\n"
	"            tunnel.mode = source\n"
	"            pipe.filename = \"%s/%s" AUDIO_IN_SUFFIX "\"\n"
	"            audio.format = S16LE\n"
	"            audio.rate = 48000\n"
	"            audio.channels = 1\n"
	"            audio.position = [ MONO ]\n"
	"            node.name = android-mic\n"
	"            stream.props = {\n"
	"                node.description = \"Android microphone\"\n"
	"                priority.session = 3000\n"
	"            }\n"
	"        }\n"
	"        flags = [ nofail ]\n"
	"    }\n"
	"]\n";

static void build_audio_conf(int root, const char *name, char *out, size_t cap)
{
	char path[PROGRAM_PATH_MAX];
	size_t used = (size_t)snprintf(out, cap, AUDIO_MODULES, AUDIO_DIR_IN_CONTAINER, name, AUDIO_DIR_IN_CONTAINER, name);
	const char *open = "context.exec = [\n";
	for (size_t i = 0; i < sizeof AUDIO_HELPERS / sizeof *AUDIO_HELPERS && used < cap; i++) {
		if (find_program(root, AUDIO_HELPERS[i], path, sizeof path))
			continue;
		used += (size_t)snprintf(out + used, cap - used, "%s    { path = \"%s\" }\n", open, path);
		open = "";
	}
	if (!*open && used < cap)
		snprintf(out + used, cap - used, "]\n");
}

/* Folders made for the fragment: the container's root owns them and everyone reads them, whatever the
 * daemon's umask. */
static int give_dir_to_container(void *ctx, int dirfd, const char *name)
{
	const struct session_target *t = ctx;
	fchmodat(dirfd, name, 0755, 0);
	return t->ops->chown_at(NULL, dirfd, name, t->id_base, t->id_base);
}

static int write_audio_conf(const struct session_target *t)
{
	char text[4096];
	build_audio_conf(t->root_fd, t->name ? t->name : "", text, sizeof text);
	if (make_dirs_in_root(t->root_fd, AUDIO_CONF_DIR, 0755, give_dir_to_container, (void *)t))
		return -1;
	int fd = open_in_root(t->root_fd, AUDIO_CONF, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
	if (fd < 0)
		return -1;
	size_t len = strlen(text);
	int failed = write(fd, text, len) != (ssize_t)len || fchmod(fd, 0644) || t->ops->chown_at(NULL, fd, "", t->id_base, t->id_base);
	close(fd);
	return failed ? -1 : 0;
}

/* ---- the pieces ---------------------------------------------------------------------------- */

struct launcher {
	const char *needs[NEEDS_MAX]; /* programs that must all be there; NULL ends the list */
	void (*build)(struct command *c, program_paths paths);
	int from_bundle;              /* the programs come from the X11 bundle, not the rootfs */
};

struct piece {
	const char *name;
	const char *runs_as[RUNS_AS_MAX]; /* argv[0] base names that show the piece runs */
	struct launcher launchers[2];     /* the first whose programs are all there */
	int (*prepare)(const struct session_target *t);
	int is_root;                      /* runs as the container's root, not its user */
	int (*is_done)(const struct session_target *t); /* a one-time piece: nothing left to do */
};

/* The distro's programs first, then the bundle's; X11 the other way round: the bundle's Xwayland has glamor,
 * DRI3 and GLX with its own Mesa, the same on every distro, and a distro's is only the fallback. No dbus-broker: it needs
 * systemd's user instance, which no container runs, and left alone it keeps a socket nobody answers. */
static const struct piece PIECES[] = {
	{ "locale", { "localedef" }, { { { "localedef" }, build_locale, 0 } }, NULL, 1, has_wanted_locale },
	{ "pacman-keyring", { "pacman-key" }, { { { "sh", "pacman-key" }, build_pacman_keyring, 0 } }, NULL, 1, has_pacman_keyring },
	{ "base-packages", { "pc-base-packages" }, { { { "sh" }, build_base_packages, 0 } }, NULL, 1, has_base_packages },
	{ "system-bus", { "pc-system-bus" }, { { { "pc-system-bus" }, build_system_bus, 1 } }, NULL, 1, NULL },
	{ "flatpak-repo", { "flatpak" }, { { { "flatpak" }, build_flatpak_repo, 0 } }, NULL, 1, has_flatpak_repo },
	{ "flatpak-user-remote", { "flatpak" }, { { { "flatpak" }, build_flatpak_user_remote, 0 } }, NULL, 0, has_flatpak_user_remote },
	{ "bus",
	  { "dbus-daemon" },
	  { { { "dbus-daemon" }, build_dbus_daemon, 0 }, { { "dbus-daemon" }, build_bundle_dbus_daemon, 1 } },
	  NULL, 0, NULL },
	{ "tray", { "pc-tray" }, { { { "pc-tray" }, build_tray, 1 } }, NULL, 0, NULL },
	{ "notifications", { "pc-notifications" }, { { { "pc-notifications" }, build_notifications, 1 } }, NULL, 0, NULL },
	{ "portal", { "pc-portal" }, { { { "pc-portal" }, build_portal, 1 } }, NULL, 0, NULL },
	{ "screen-reader", { "orca" }, { { { "orca" }, build_screen_reader, 0 } }, NULL, 0, is_screen_reader_off },
	{ "sound", { "pipewire" }, { { { "pipewire" }, build_pipewire, 0 } }, write_audio_conf, 0, NULL },
	{ "x11",
	  { "xwayland-satellite" },
	  { { { "xwayland-satellite", "Xwayland" }, build_satellite, 1 }, { { "xwayland-satellite", "Xwayland" }, build_satellite, 0 } },
	  NULL, 0, NULL },
	{ "tray-x11", { "pc-tray-x11" }, { { { "pc-tray-x11" }, build_tray, 1 } }, NULL, 0, NULL },
};

static int has_line(const char *text, const char *line)
{
	size_t len = strlen(line);
	for (const char *p = text; *p; p += strcspn(p, "\n") + 1)
		if (!strncmp(p, line, len) && p[len] == '\n')
			return 1;
	return 0;
}

static int is_running(const struct piece *p, const char *programs)
{
	for (int i = 0; i < RUNS_AS_MAX && p->runs_as[i]; i++)
		if (has_line(programs, p->runs_as[i]))
			return 1;
	return 0;
}

/* A program of the bundle: checked on the host, where the daemon sees the bundle, and named by its path in
 * the container. */
static int find_bundle_program(const char *bundle, const char *name, char *out, size_t cap)
{
	char host[PATH_MAX];
	if (!bundle)
		return -1;
	snprintf(host, sizeof host, "%s/bin/%s", bundle, name);
	if (access(host, X_OK))
		return -1;
	snprintf(out, cap, "%s/bin/%s", BUNDLE_ROOT, name);
	return 0;
}

static int find_launcher_program(const struct session_target *t, const struct launcher *l, const char *name, char *out,
				 size_t cap)
{
	return l->from_bundle ? find_bundle_program(t->env->x11_bundle, name, out, cap) : find_program(t->root_fd, name, out, cap);
}

static int find_launcher_programs(const struct session_target *t, const struct launcher *l, program_paths paths)
{
	if (!l->build)
		return -1;
	for (int i = 0; i < NEEDS_MAX && l->needs[i]; i++)
		if (find_launcher_program(t, l, l->needs[i], paths[i], sizeof paths[i]))
			return -1;
	return 0;
}

static int run_as(const struct session_target *t, const char *name, int is_root, struct command *c)
{
	char error[256] = "";
	int pty = -1, pid = 0;
	unsigned id = is_root ? 0 : CONTAINER_USER_ID;
	struct exec_spec spec = { t->init_pid, t->cgroup_dir, c->argv, t->envp, is_root ? "/" : t->home, id, id,
				  0, 0, 0, t->id_base, t->env->is_rootless, NULL };
	if (t->ops->exec_in(t->env, &spec, &pty, &pid, error, sizeof error)) {
		fprintf(stderr, "pc-containerd: session %s: %s\n", name, error);
		return 0;
	}
	return 1;
}

static int run_command(const struct session_target *t, const struct piece *p, struct command *c)
{
	return run_as(t, p->name, p->is_root, c);
}

static int start_piece(const struct session_target *t, const struct piece *p)
{
	program_paths paths;
	for (size_t i = 0; i < sizeof p->launchers / sizeof *p->launchers; i++) {
		struct command c = { .count = 0, .t = t };
		if (find_launcher_programs(t, &p->launchers[i], paths))
			continue;
		if (p->prepare && p->prepare(t)) {
			fprintf(stderr, "pc-containerd: session %s: could not write its files\n", p->name);
			return 0;
		}
		p->launchers[i].build(&c, paths);
		return run_command(t, p, &c);
	}
	return 0;
}

int start_session(const struct session_target *t)
{
	static char programs[PROGRAMS_TEXT_MAX];
	int started = 0;
	/* Requests are served by one process per connection: two execs at once must not both start a piece. */
	flock(t->root_fd, LOCK_EX);
	if (list_group_programs(t->cgroup_dir, t->env->proc, programs, sizeof programs) >= 0)
		for (size_t i = 0; i < sizeof PIECES / sizeof *PIECES; i++)
			started += !(PIECES[i].is_done && PIECES[i].is_done(t)) && !is_running(&PIECES[i], programs) &&
				   start_piece(t, &PIECES[i]);
	flock(t->root_fd, LOCK_UN);
	return started;
}

/* ---- XDG autostart ------------------------------------------------------------------------- */

void run_autostart(const struct session_target *t, const struct app_places *places)
{
	static char script[AUTOSTART_SCRIPT_MAX];
	struct desktop_app *apps = NULL;
	int count = list_autostart_in(places, &apps);
	int length = count > 0 ? build_autostart_script(apps, count, CONTAINER_USER_ID, script, sizeof script) : -1;
	free(apps);
	if (length < 0)
		return;
	struct command c = { .argv = { "/bin/sh", "-c", script, NULL }, .count = 3, .t = t };
	run_as(t, "autostart", 0, &c);
}

/* ---- sound and graphics packages ------------------------------------------------------------ */

/* The end of the script is the end of its pty: nothing is read from it (the script logs to a file), the master is
 * held until the slave closes. */
static void wait_for_end(int pty)
{
	char buf[256];
	struct pollfd p = { pty, POLLIN, 0 };
	for (int i = 0; i < BASE_WAIT_SECONDS; i++) {
		int ready = poll(&p, 1, 1000);
		if (ready > 0 && read(pty, buf, sizeof buf) <= 0 && errno != EINTR && errno != EAGAIN)
			return;
	}
}

/* The BASE_FAIL_* code the script left in BASE_FAILED, or -1 when it left none (it could not even start, or the
 * failure has no code). A container's root writes the file: only a regular file and a known code count. */
static int read_base_failure(const struct session_target *t)
{
	static const int CODES[] = { BASE_FAIL_REFRESH, BASE_FAIL_KEYS, BASE_FAIL_INSTALL };
	char text[16] = "";
	struct stat st;
	int fd = open_in_root(t->root_fd, BASE_FAILED, O_RDONLY | O_NONBLOCK | O_NOFOLLOW, 0);
	ssize_t n = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) ? read(fd, text, sizeof text - 1) : -1;
	if (fd >= 0)
		close(fd);
	int code = n > 0 ? atoi(text) : -1;
	for (size_t i = 0; i < sizeof CODES / sizeof *CODES; i++)
		if (CODES[i] == code)
			return code;
	return -1;
}

int install_base_packages(const struct session_target *t)
{
	char script[SCRIPT_MAX], error[256] = "";
	int pty = -1, pid = 0;
	const struct base_profile *profile = find_base_profile(t->distro);
	if (!profile)
		return 0;
	if (build_base_script(profile, 1, script, sizeof script))
		return -1;
	char *argv[] = { "/bin/sh", "-c", script, NULL };
	struct exec_spec spec = { t->init_pid, t->cgroup_dir, argv, t->envp, "/", 0, 0, 1, 24, 80, t->id_base, t->env->is_rootless, NULL };
	if (t->ops->exec_in(t->env, &spec, &pty, &pid, error, sizeof error)) {
		fprintf(stderr, "pc-containerd: base packages: %s\n", error);
		return -1;
	}
	if (pty >= 0) {
		wait_for_end(pty);
		close(pty);
	}
	return has_file(t, BASE_DONE) ? 0 : read_base_failure(t);
}

/* Written when the container is created: root's, readable by everyone, in a folder made as the script's. */
void mark_base_packages(const struct session_target *t)
{
	if (!find_base_profile(t->distro) || make_dirs_in_root(t->root_fd, "var/lib/pc-containerd", 0755, give_dir_to_container, (void *)t))
		return;
	int fd = open_in_root(t->root_fd, BASE_TODO, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
	if (fd < 0)
		return;
	fchmod(fd, 0644);
	t->ops->chown_at(NULL, fd, "", t->id_base, t->id_base);
	close(fd);
}

/* ---- Android's settings -------------------------------------------------------------------- */

#define ZONE_TEMP ".localtime.pc-containerd"
#define ZONE_NAME_TEMP ".timezone.pc-containerd"

static int is_regular_in_root(int root, const char *rel)
{
	struct stat st;
	int fd = open_in_root(root, rel, O_PATH, 0);
	int found = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode);
	if (fd >= 0)
		close(fd);
	return found;
}

static int write_temp_at(int dir, const char *name, const char *data, size_t len)
{
	unlinkat(dir, name, 0);
	int fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
	if (fd < 0)
		return -1;
	int failed = write(fd, data, len) != (ssize_t)len || fchmod(fd, 0644);
	close(fd);
	return failed ? -1 : 0;
}

/* /etc/localtime names the distro's zoneinfo file when it has one (programs read the zone's name from the link),
 * else holds the zone's TZif data from Android's tzdata, so a distro without tzdata gets it too. Replaced with a
 * rename: glibc programs that run see the new file at their next localtime() (TZ stays unset for that). */
static void write_localtime(const struct session_target *t, int dir, const char *zone)
{
	char rel[128], link[136];
	size_t len = 0;
	snprintf(rel, sizeof rel, "usr/share/zoneinfo/%s", zone);
	snprintf(link, sizeof link, "../%s", rel);
	int has_zoneinfo = is_regular_in_root(t->root_fd, rel);
	char *data = has_zoneinfo ? NULL : read_zone_data(t->env->tzdata, zone, &len);
	unlinkat(dir, ZONE_TEMP, 0);
	int failed = has_zoneinfo ? symlinkat(link, dir, ZONE_TEMP) : !data || write_temp_at(dir, ZONE_TEMP, data, len);
	free(data);
	if (failed)
		return;
	t->ops->chown_at(NULL, dir, ZONE_TEMP, t->id_base, t->id_base);
	renameat(dir, ZONE_TEMP, dir, "localtime");
}

/* Debian's name of the zone, kept when the distro has the file. */
static void write_zone_name(const struct session_target *t, int dir, const char *zone)
{
	char text[80];
	struct stat st;
	if (fstatat(dir, "timezone", &st, AT_SYMLINK_NOFOLLOW) || !S_ISREG(st.st_mode))
		return;
	snprintf(text, sizeof text, "%s\n", zone);
	if (write_temp_at(dir, ZONE_NAME_TEMP, text, strlen(text)))
		return;
	t->ops->chown_at(NULL, dir, ZONE_NAME_TEMP, t->id_base, t->id_base);
	renameat(dir, ZONE_NAME_TEMP, dir, "timezone");
}

static void write_time_zone(const struct session_target *t)
{
	char base[64];
	const char *zone = t->settings->time_zone;
	int dir = *zone ? open_parent_in_root(t->root_fd, "etc/localtime", base, sizeof base, give_dir_to_container, (void *)t) : -1;
	if (dir < 0)
		return;
	write_localtime(t, dir, zone);
	write_zone_name(t, dir, zone);
	close(dir);
}

/* GSettings, through the session bus: the script waits for it, as the container may have just started. */
static void write_appearance(const struct session_target *t)
{
	static char script[SCRIPT_MAX];
	char gsettings[PROGRAM_PATH_MAX];
	struct command c = { .count = 0, .t = t };
	if (find_program(t->root_fd, "gsettings", gsettings, sizeof gsettings) ||
	    !build_appearance_script(t->settings, CONTAINER_USER_ID, script, sizeof script))
		return;
	add_arg(&c, "/bin/sh");
	add_arg(&c, "-c");
	add_arg(&c, "%s", script);
	run_as(t, "appearance", 0, &c);
}

void apply_settings(const struct session_target *t)
{
	if (!t->settings || t->env->is_rootless)
		return;
	write_time_zone(t);
	write_appearance(t);
}
