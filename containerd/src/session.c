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
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#include "antigravity.h"
#include "audio.h"
#include "autostart.h"
#include "basepkgs.h"
#include "cgroup.h"
#include "ids.h"
#include "inroot.h"
#include "runtime.h"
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

/* An executable file of that name in the rootfs, looked up as the default PATH of the exec environment would
 * (DEFAULT_PATH), as an absolute path inside the container; -1 when there is none. */
static int find_program(int root, const char *name, char *out, size_t cap)
{
	char rel[PATH_MAX];
	struct stat st;
	for (const char *dir = DEFAULT_PATH; *dir;) {
		size_t len = strcspn(dir, ":");
		snprintf(rel, sizeof rel, "%.*s/%s", (int)len - 1, dir + 1, name);
		dir += len + (dir[len] == ':');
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

static int is_user_bus_from_systemd(const struct session_target *t);

/* How long the bus piece waits for systemd --user's own session bus before it serves one itself. */
#define USER_BUS_WAIT_SECONDS 30

/* A container whose systemd starts the user's manager gets the session bus from it (dbus.socket of the user, README
 * "systemd"): the bus piece then waits for that socket and steps aside when it comes, and starts our dbus-daemon only
 * when it did not come in time (the manager did not start). The command follows as "$0" "$@". */
static void add_user_bus_wait(struct command *c)
{
	if (!is_user_bus_from_systemd(c->t))
		return;
	add_arg(c, "/bin/sh");
	add_arg(c, "-c");
	add_arg(c,
		"i=0; while [ $i -lt %d ]; do [ -S /run/user/%u/bus ] && exit 0; sleep 1; i=$((i + 1)); done\n"
		"exec \"$0\" \"$@\"\n",
		USER_BUS_WAIT_SECONDS, CONTAINER_USER_ID);
}

static void build_dbus_daemon(struct command *c, program_paths paths)
{
	add_user_bus_wait(c);
	add_arg(c, "%s", paths[0]);
	add_arg(c, "--session");
	add_arg(c, "--address=unix:path=/run/user/%u/bus", CONTAINER_USER_ID);
	add_arg(c, "--nofork");
}

/* The bundle's dbus-daemon reads its own session.conf: the distro may have none. --config-file alone, as
 * --session would also ask for the distro's file and dbus-daemon refuses both. */
static void build_bundle_dbus_daemon(struct command *c, program_paths paths)
{
	add_user_bus_wait(c);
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

/* The user's own Flatpak installation (FLATPAK_USER_DIR, runtime.c) starts with no remote, and the system one needs
 * flatpak-system-helper and polkit (container_files.c writes the polkit rule). Without a remote of the user's,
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

/* The first bytes of a regular file of the rootfs (its root writes them) into text; "" when there is none. */
static void read_root_text(const struct session_target *t, const char *rel, char *text, size_t cap)
{
	struct stat st;
	int fd = open_in_root(t->root_fd, rel, O_RDONLY | O_NONBLOCK | O_NOFOLLOW, 0);
	ssize_t n = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) ? read(fd, text, cap - 1) : -1;
	if (fd >= 0)
		close(fd);
	text[n > 0 ? n : 0] = 0;
}

/* Done when nothing is pending and the last run recorded today's list (basepkgs.h, BASE_DONE), or the distribution
 * has no packages in basepkgs.c. A container made before the list changed, or before the stamp existed, gets the
 * packages it lacks once more (#735). */
static int has_base_packages(const struct session_target *t)
{
	char done[BASE_STAMP_MAX + 2];
	const struct base_profile *profile = find_base_profile(t->distro);
	if (!profile)
		return 1;
	read_root_text(t, BASE_DONE, done, sizeof done);
	return !has_file(t, BASE_TODO) && is_base_stamp_current(profile, done);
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

/* ---- media players (PcWayland's x11/pc-mpris) ------------------------------------------------- */

/* The session's MPRIS players (org.mpris.MediaPlayer2.*) as Android media sessions, through the compositor's bridge;
 * it waits for the bus, and for the compositor. */
static void build_mpris(struct command *c, program_paths paths) { add_arg(c, "%s", paths[0]); }

/* ---- the portal (PcWayland's x11/pc-portal) ------------------------------------------------- */

/* The xdg-desktop-portal backend of the session (org.freedesktop.impl.portal.desktop.capivaos): file
 * picker, screenshots, printing, inhibit and Android's look through the compositor's bridge. */
static void build_portal(struct command *c, program_paths paths) { add_arg(c, "%s", paths[0]); }

/* ---- Android's sound devices and cameras (PcWayland's x11/pc-audio and x11/pc-camera) ------------------------ */

/* The programs of the session seen at this round's start (start_session sets it under its lock): the audio piece
 * looks at the portal in it. */
static const char *round_programs = "";

static int has_line(const char *text, const char *line);
static int find_bundle_program(const char *bundle, const char *name, char *out, size_t cap);

/* Android's sound devices as PipeWire sinks and sources (x11/pc-audio); it waits for PipeWire and the bridge, and a
 * second one finds its lock taken and ends. */
static void build_audio(struct command *c, program_paths paths) { add_arg(c, "%s", paths[0]); }

/* pc-portal starts pc-audio itself, with its log (/var/tmp/pc-portal.log), once it has the session bus. So the piece
 * is left to it while the portal is about to start in this round (not running yet, and in the bundle); it only starts
 * pc-audio when the portal already ran without it, or the bundle has no portal. */
static int is_audio_left_to_portal(const struct session_target *t)
{
	char path[PROGRAM_PATH_MAX];
	return !has_line(round_programs, "pc-portal") && !find_bundle_program(t->env->x11_bundle, "pc-portal", path, sizeof path);
}

/* Android's cameras as PipeWire camera nodes (PcWayland's x11/pc-camera); it waits for PipeWire and the bridge. */
static void build_camera(struct command *c, program_paths paths) { add_arg(c, "%s", paths[0]); }

/* ---- the screen reader ------------------------------------------------------------------------ */

/* Orca, when the person asked for a screen reader with the session (features, PROTOCOL.md). It gets its keys from
 * PcWayland's org.freedesktop.a11y.KeyboardMonitor (x11/pc-a11y, started by D-Bus when Orca asks for it). */
static void build_screen_reader(struct command *c, program_paths paths) { add_arg(c, "%s", paths[0]); }

/* Fcitx5, when the container has it (#734): once per session, as the container's user, with the session's Wayland and
 * X11. Its Wayland frontend binds PcWayland's zwp_input_method_v2, so it serves the text fields of Wayland apps
 * instead of Android's keyboard; Ubuntu's im-config would start it only in an X session, which this is not.
 * --replace takes over from one the person started by hand. */
static void build_input_method(struct command *c, program_paths paths)
{
	add_arg(c, "%s", paths[0]);
	add_arg(c, "--replace");
}

static int is_screen_reader_off(const struct session_target *t)
{
	struct pc_features f;
	unsigned user = (t->id_base - HOST_ID_START) / AID_USER_OFFSET;
	read_user_features(t->env, user, &f);
	return !f.screen_reader;
}

/* Folders made for the fragment: the container's root owns them and everyone reads them, whatever the
 * daemon's umask. */
static int give_dir_to_container(void *ctx, int dirfd, const char *name)
{
	const struct session_target *t = ctx;
	fchmodat(dirfd, name, 0755, 0);
	return t->ops->chown_at(NULL, dirfd, name, t->id_base, t->id_base);
}

/* ---- systemd's own system bus ------------------------------------------------------------------ */

/* A container whose init is systemd starts the distro's D-Bus from dbus.socket: the bundle's bus would take the same
 * socket. One without the distro's D-Bus still gets the bundle's. */
static int is_bus_from_systemd(const struct session_target *t)
{
	return t->is_systemd && (has_file(t, "usr/lib/systemd/system/dbus.socket") || has_file(t, "lib/systemd/system/dbus.socket"));
}

/* ---- systemd's user manager (README, "systemd") ----------------------------------------------------- */

/* A container whose init is systemd and that has systemd's user@.service gets the user's manager (systemd --user):
 * apps that ask for org.freedesktop.systemd1 on the session bus (Tauri apps such as Patina), user units and
 * systemctl --user need it. Without logind nothing starts it, so the daemon does. */
static int is_user_manager_wanted(const struct session_target *t)
{
	return t->is_systemd && (has_file(t, "usr/lib/systemd/system/user@.service") || has_file(t, "lib/systemd/system/user@.service"));
}

static int is_user_manager_off(const struct session_target *t) { return !is_user_manager_wanted(t); }

/* The user's manager also brings the session bus when the distro has the user's dbus.socket (Debian and Ubuntu:
 * dbus-user-session; Fedora and Arch: with D-Bus). */
static int is_user_bus_from_systemd(const struct session_target *t)
{
	return is_user_manager_wanted(t) &&
	       (has_file(t, "usr/lib/systemd/user/dbus.socket") || has_file(t, "lib/systemd/user/dbus.socket"));
}

/* As the container's root, at every start and exec (it ends at once while user@<uid> runs):
 * - user-runtime-dir@<uid> would mount a new tmpfs on /run/user/<uid>, hiding the sockets the session's pieces have
 *   there; the folder exists already (the init makes it), so its start and stop do nothing;
 * - user@<uid> gets XDG_RUNTIME_DIR and the bus address, which pam_systemd gives only with a logind session;
 * - the user units of what the session's pieces run themselves are masked: PipeWire (our sound piece writes its
 *   Android sink), PulseAudio, and gnome-keyring (our keyring piece unlocks it with the container's password);
 * - once systemd answers (at most 90 s), the manager starts. */
static const char USER_MANAGER_SCRIPT[] =
	"u=%u\n"
	"systemctl is-active -q user@$u.service 2>/dev/null && exit 0\n"
	"r=0\n"
	"d=/etc/systemd/system/user-runtime-dir@$u.service.d\n"
	"[ -f $d/pc-containerd.conf ] || { mkdir -p $d && printf '[Service]\\nExecStart=\\nExecStart=/bin/true\\nExecStop=\\nExecStop=/bin/true\\n' >$d/pc-containerd.conf; r=1; }\n"
	"d=/etc/systemd/system/user@$u.service.d\n"
	"[ -f $d/pc-containerd.conf ] || { mkdir -p $d && printf \"[Service]\\nEnvironment=XDG_RUNTIME_DIR=/run/user/$u DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/$u/bus\\n\" >$d/pc-containerd.conf; r=1; }\n"
	"mkdir -p /etc/systemd/user\n"
	"for n in pipewire.socket pipewire.service pipewire-pulse.socket pipewire-pulse.service wireplumber.service \\\n"
	"\tpulseaudio.socket pulseaudio.service gnome-keyring-daemon.socket gnome-keyring-daemon.service; do\n"
	"\t[ -e /etc/systemd/user/$n ] || [ -L /etc/systemd/user/$n ] || ln -s /dev/null /etc/systemd/user/$n\n"
	"done\n"
	"i=0\n"
	"while [ $i -lt 90 ]; do\n"
	"\tcase \"$(systemctl is-system-running 2>/dev/null)\" in ''|offline|unknown) sleep 1; i=$((i + 1)) ;; *) break ;; esac\n"
	"done\n"
	"[ $r = 0 ] || systemctl daemon-reload\n"
	"exec systemctl start user@$u.service\n";

static void build_user_manager(struct command *c, program_paths paths)
{
	add_arg(c, "%s", paths[0]);
	add_arg(c, "-c");
	add_arg(c, USER_MANAGER_SCRIPT, CONTAINER_USER_ID);
}

/* As the container's user: once its manager answers (at most 90 s), the session's environment goes to it, so user
 * units (and what D-Bus starts through them) reach the compositor, X11, the sound server and Android's links. */
static void build_user_environment(struct command *c, program_paths paths)
{
	add_arg(c, "%s", paths[0]);
	add_arg(c, "-c");
	add_arg(c, "i=0; until systemctl --user show-environment >/dev/null 2>&1 || [ $i -ge 90 ]; do sleep 1; i=$((i + 1)); done\n"
		   "exec systemctl --user import-environment DISPLAY WAYLAND_DISPLAY XDG_SESSION_TYPE XDG_CURRENT_DESKTOP XDG_DATA_DIRS "
		   "XDG_DESKTOP_PORTAL_DIR XDG_RUNTIME_DIR DBUS_SESSION_BUS_ADDRESS QT_QPA_PLATFORM QT_QPA_PLATFORMTHEME XCURSOR_SIZE "
		   "PULSE_SERVER BROWSER PC_STORAGE FLATPAK_USER_DIR LANG PATH QT_IM_MODULE XMODIFIERS\n");
}

/* The bus piece runs while a dbus-daemon of the session's runs: one started with --system (or the system's
 * configuration) is the system bus, which a container's own D-Bus or a person may run, and is not it. ("pc-session-bus"
 * in the table is no process name: this test decides.) */
static int is_session_bus_running(const struct session_target *t)
{
	static const char *const SYSTEM_ARGS[] = { "--system", "/system.conf", NULL };
	return has_group_program_without(t->cgroup_dir, t->env->proc, "dbus-daemon", SYSTEM_ARGS);
}

/* ---- the keyring (README, "Keyring") ------------------------------------------------------------- */

/* The login keyring's password, made at the first start and kept in the rootfs (it goes with the container's backups),
 * readable by the container's user alone: there is no login whose password PAM could hand to gnome-keyring. */
#define KEYRING_DIR "var/lib/pc-containerd/keyring"
#define KEYRING_SECRET KEYRING_DIR "/secret"
#define KEYRING_SECRET_BYTES 32

static int give_to_user(const struct session_target *t, int dirfd, const char *name, mode_t mode)
{
	fchmodat(dirfd, name, mode, 0);
	return t->ops->chown_at(NULL, dirfd, name, t->id_base + CONTAINER_USER_ID, t->id_base + CONTAINER_USER_ID);
}

static int write_keyring_secret(const struct session_target *t)
{
	unsigned char bytes[KEYRING_SECRET_BYTES];
	char text[KEYRING_SECRET_BYTES * 2 + 1];
	if (has_file(t, KEYRING_SECRET))
		return 0;
	if (make_dirs_in_root(t->root_fd, "var/lib/pc-containerd", 0755, give_dir_to_container, (void *)t))
		return -1;
	int parent = open_in_root(t->root_fd, "var/lib/pc-containerd", O_PATH | O_DIRECTORY, 0);
	if (parent < 0)
		return -1;
	if (!mkdirat(parent, "keyring", 0700))
		give_to_user(t, parent, "keyring", 0700);
	int dir = open_in_root(t->root_fd, KEYRING_DIR, O_PATH | O_DIRECTORY, 0);
	close(parent);
	int fd = dir < 0 || getentropy(bytes, sizeof bytes) ? -1 : openat(dir, "secret", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	for (size_t i = 0; i < sizeof bytes; i++)
		snprintf(text + i * 2, 3, "%02x", bytes[i]);
	int failed = fd < 0 || write(fd, text, strlen(text)) != (ssize_t)strlen(text) || give_to_user(t, fd, "", 0600);
	if (fd >= 0)
		close(fd);
	if (dir >= 0)
		close(dir);
	return failed ? -1 : 0;
}

/* The secrets component only (no SSH or GPG agent of its own): org.freedesktop.secrets on the session bus, which
 * libsecret (VS Code, Chrome, GitHub Desktop, Element) and the Secret portal use. --unlock takes the password on
 * stdin and makes the login keyring with it the first time. */
static void build_keyring(struct command *c, program_paths paths)
{
	add_arg(c, "/bin/sh");
	add_arg(c, "-c");
	add_arg(c, "exec %s --foreground --unlock --components=secrets </" KEYRING_SECRET " >/dev/null", paths[0]);
}

/* ---- printing (README, "Printing") --------------------------------------------------------------- */

/* PcWayland's CUPS backend in the X11 bundle, and where the distro's CUPS runs its backends. CUPS refuses a backend
 * that root does not own (the bundle's files show as nobody in a container), so it is copied in as the container's root. */
#define CUPS_BACKEND_BUNDLE "lib/cups/backend/android"
#define CUPS_BACKEND "usr/lib/cups/backend/android"
#define CUPS_PPD "etc/cups/pc-android.ppd"
#define CUPS_QUEUE_DONE "etc/cups/ppd/Android.ppd"
#define CUPS_BACKEND_MAX (4 << 20)

/* A PostScript printer description that takes PDF as it is (cupsFilter2 with "-"): the backend hands the PDF to
 * Android's print dialog, which picks the printer, the paper and the copies. */
static const char ANDROID_PPD[] =
	"*PPD-Adobe: \"4.3\"\n"
	"*FormatVersion: \"4.3\"\n"
	"*FileVersion: \"1.0\"\n"
	"*LanguageVersion: English\n"
	"*LanguageEncoding: ISOLatin1\n"
	"*PCFileName: \"PCANDRD.PPD\"\n"
	"*Manufacturer: \"Android\"\n"
	"*Product: \"(Android)\"\n"
	"*ModelName: \"Android printing\"\n"
	"*ShortNickName: \"Android printing\"\n"
	"*NickName: \"Android printing (PDF)\"\n"
	"*PSVersion: \"(3010.000) 0\"\n"
	"*LanguageLevel: \"3\"\n"
	"*ColorDevice: True\n"
	"*DefaultColorSpace: RGB\n"
	"*FileSystem: False\n"
	"*Throughput: \"1\"\n"
	"*LandscapeOrientation: Plus90\n"
	"*TTRasterizer: Type42\n"
	"*cupsVersion: 2.2\n"
	"*cupsFilter2: \"application/pdf application/vnd.cups-pdf 0 -\"\n"
	"*OpenUI *PageSize/Media Size: PickOne\n"
	"*OrderDependency: 10 AnySetup *PageSize\n"
	"*DefaultPageSize: A4\n"
	"*PageSize A4/A4: \"<</PageSize[595 842]>>setpagedevice\"\n"
	"*PageSize Letter/US Letter: \"<</PageSize[612 792]>>setpagedevice\"\n"
	"*CloseUI: *PageSize\n"
	"*OpenUI *PageRegion/Media Size: PickOne\n"
	"*OrderDependency: 10 AnySetup *PageRegion\n"
	"*DefaultPageRegion: A4\n"
	"*PageRegion A4/A4: \"<</PageSize[595 842]>>setpagedevice\"\n"
	"*PageRegion Letter/US Letter: \"<</PageSize[612 792]>>setpagedevice\"\n"
	"*CloseUI: *PageRegion\n"
	"*DefaultImageableArea: A4\n"
	"*ImageableArea A4/A4: \"0 0 595 842\"\n"
	"*ImageableArea Letter/US Letter: \"0 0 612 792\"\n"
	"*DefaultPaperDimension: A4\n"
	"*PaperDimension A4/A4: \"595 842\"\n"
	"*PaperDimension Letter/US Letter: \"612 792\"\n";

static int write_root_file(const struct session_target *t, const char *rel, const char *data, size_t len, mode_t mode)
{
	char base[64];
	int dir = open_parent_in_root(t->root_fd, rel, base, sizeof base, give_dir_to_container, (void *)t);
	if (dir < 0)
		return -1;
	unlinkat(dir, base, 0);
	int fd = openat(dir, base, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
	int failed = fd < 0 || write(fd, data, len) != (ssize_t)len || fchmod(fd, mode) || t->ops->chown_at(NULL, fd, "", t->id_base, t->id_base);
	if (fd >= 0)
		close(fd);
	close(dir);
	return failed ? -1 : 0;
}

/* The bundle's backend, copied in when the distro has CUPS's backend folder, and the description. */
static int write_cups_files(const struct session_target *t)
{
	char host[PATH_MAX];
	size_t len = 0;
	struct stat st;
	int fd = open_in_root(t->root_fd, "usr/lib/cups/backend", O_PATH | O_DIRECTORY, 0);
	/* Without the distro's backend folder or the bundle's backend, cupsd still runs for the person's own printers. */
	if (fd < 0 || !t->env->x11_bundle)
		return fd >= 0 ? close(fd), 0 : 0;
	close(fd);
	snprintf(host, sizeof host, "%s/" CUPS_BACKEND_BUNDLE, t->env->x11_bundle);
	int src = open(host, O_RDONLY | O_CLOEXEC);
	char *data = src >= 0 && !fstat(src, &st) && st.st_size > 0 && st.st_size < CUPS_BACKEND_MAX ? malloc((size_t)st.st_size) : NULL;
	len = data && read(src, data, (size_t)st.st_size) == st.st_size ? (size_t)st.st_size : 0;
	if (src >= 0)
		close(src);
	/* 0700: CUPS runs a backend that others cannot read as root, which hands the job to Android as cupsd's own. */
	if (len && (write_root_file(t, CUPS_BACKEND, data, len, 0700) || write_root_file(t, CUPS_PPD, ANDROID_PPD, strlen(ANDROID_PPD), 0644)))
		fprintf(stderr, "pc-containerd: session cups: no Android printer\n");
	free(data);
	return 0;
}

static void build_cupsd(struct command *c, program_paths paths)
{
	add_arg(c, "%s", paths[0]);
	add_arg(c, "-f");
}

/* The queue, once, after cupsd listens: the default printer of the container, as Android's default is the dialog's. */
static void build_cups_queue(struct command *c, program_paths paths)
{
	add_arg(c, "/bin/sh");
	add_arg(c, "-c");
	add_arg(c,
		"i=0; until %s -r >/dev/null 2>&1 || [ $i -ge 50 ]; do sleep 0.2 2>/dev/null || sleep 1; i=$((i+1)); done\n"
		"%s -p Android -E -v android:/ -P /" CUPS_PPD " -D 'Android' && %s -d Android\n",
		paths[0], paths[1], paths[1]);
}

static int has_cups_queue(const struct session_target *t) { return has_file(t, CUPS_QUEUE_DONE) || !has_file(t, CUPS_BACKEND); }

/* ---- Google Antigravity SSH bridge ------------------------------------------------------------ */

static void build_antigravity_sshd(struct command *c, program_paths paths)
{
	char script[SCRIPT_MAX];
	if (build_antigravity_sshd_script(paths[1], paths[2], script, sizeof script))
		return;
	add_arg(c, "%s", paths[0]);
	add_arg(c, "-c");
	add_arg(c, "%s", script);
}

static void build_antigravity_dropbear(struct command *c, program_paths paths)
{
	char script[SCRIPT_MAX];
	struct antigravity_auth auth;
	unsigned user = c->t->id_base >= HOST_ID_START ? (c->t->id_base - HOST_ID_START) / AID_USER_OFFSET : 0;
	read_antigravity_auth(c->t->env, user, &auth);
	if (build_antigravity_dropbear_script(paths[1], paths[2], auth.ssh_port, script, sizeof script))
		return;
	add_arg(c, "%s", paths[0]);
	add_arg(c, "-c");
	add_arg(c, "%s", script);
}

static void build_antigravity_install_sshd(struct command *c, program_paths paths)
{
	char script[SCRIPT_MAX];
	if (build_antigravity_install_sshd_script(c->t->distro, script, sizeof script))
		return;
	add_arg(c, "%s", paths[0]);
	add_arg(c, "-c");
	add_arg(c, "%s", script);
}

static int is_antigravity_off(const struct session_target *t)
{
	struct pc_features f;
	unsigned user = t->id_base >= HOST_ID_START ? (t->id_base - HOST_ID_START) / AID_USER_OFFSET : 0;
	read_user_features(t->env, user, &f);
	return !is_antigravity_container(&f, t->name);
}

/* ---- PipeWire's Android sink ---------------------------------------------------------------- */

/* Started by PipeWire itself once its socket listens: no systemd orders them here. */
static const char *const AUDIO_HELPERS[] = { "wireplumber", "pipewire-pulse" };

/* The container's own pipes (audio.h): the compositor plays each container on an AudioTrack of its own, so
 * Android mixes them, and records the microphone only while the source reads (a Linux app captures). PcWayland's
 * pc-audio (x11/pc-audio/tunnels.cc) reads the pipe tunnels' args from this file and loads them in its own process
 * when PipeWire has no pipe tunnel module (before 0.3.52): this file is their only source, nofail keeps that
 * PipeWire starting. */
static const char AUDIO_MODULES[] =
	"# pc-containerd writes this file before it starts PipeWire (README, \"Session\").\n"
	"# The default sink and source are the compositor's pipes: Android plays and records them.\n"
	"# The microphone's priority is above the sink's, whose monitor is a source too.\n"
	"# PipeWire before 0.3.52 has no pipe tunnel module: PcWayland's pc-audio loads these\n"
	"# pipe tunnels in its own process, with these args.\n"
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
	"                priority.session = 3100\n"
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

/* ---- PipeWire's helpers, when PipeWire did not start them ----------------------------------------- */

/* Without a session manager PipeWire's access module never lets a sandboxed client in (a Flatpak Firefox plays
 * nothing, #794). The context.exec above starts them where the distro's PipeWire runs it (0.3.48 does; WirePlumber
 * 0.4.8 stays up there only with logind's folders, container_files.c). For a PipeWire that did not start one, each
 * helper gets a sh, as the container's user,
 * that waits for PipeWire's socket, gives PipeWire a moment to start its own, and starts it only when no process of
 * those names (comm, 15 bytes) runs by then. The lock keeps two rounds from starting two; the line goes to the
 * session's log. A newer PipeWire has started them by then and the sh ends. */
static const char SOUND_HELPER_SCRIPT[] =
	"r=/run/user/%u p=%s\n"
	"exec 9>$r/pc-%s.lock\n"
	"command -v flock >/dev/null 2>&1 && { flock -n 9 || exit 0; }\n"
	"true >>/" SESSION_LOG " 2>/dev/null && exec >>/" SESSION_LOG " 2>&1\n"
	"i=0\n"
	"while [ $i -lt 30 ] && ! [ -S $r/pipewire-0 ]; do sleep 1; i=$((i + 1)); done\n"
	"[ -S $r/pipewire-0 ] || { echo \"pc-sound: $p: not started, PipeWire did not start\"; exit 0; }\n"
	"sleep 3\n"
	"for f in /proc/[0-9]*/comm; do { read -r n <$f; } 2>/dev/null || continue; case $n in %s) exit 0 ;; esac; done\n"
	"echo \"pc-sound: $p: started, PipeWire did not start it $(date '+%%F %%T' 2>/dev/null)\"\n"
	"exec 9>&-\n"
	"exec \"$p\"\n";

static void add_sound_helper(struct command *c, program_paths paths, const char *lock, const char *names)
{
	add_arg(c, "%s", paths[0]);
	add_arg(c, "-c");
	add_arg(c, SOUND_HELPER_SCRIPT, CONTAINER_USER_ID, paths[1], lock, names);
}

/* WirePlumber, else PipeWire's older pipewire-media-session. */
static void build_session_manager(struct command *c, program_paths paths)
{
	add_sound_helper(c, paths, "session-manager", "wireplumber|pipewire-media-*");
}

/* Either pulse server serves PulseAudio programs. */
static void build_pulse_server(struct command *c, program_paths paths)
{
	add_sound_helper(c, paths, "pulse-server", "pipewire-pulse|pulseaudio");
}

static int is_pipewire_missing(const struct session_target *t)
{
	char path[PROGRAM_PATH_MAX];
	return find_program(t->root_fd, "pipewire", path, sizeof path) != 0;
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
	struct launcher launchers[3];     /* the first whose programs are all there */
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
	{ "system-bus", { "pc-system-bus" }, { { { "pc-system-bus" }, build_system_bus, 1 } }, NULL, 1, is_bus_from_systemd },
	{ "user-manager", { "pc-user-manager" }, { { { "sh", "systemctl" }, build_user_manager, 0 } }, NULL, 1, is_user_manager_off },
	{ "flatpak-repo", { "flatpak" }, { { { "flatpak" }, build_flatpak_repo, 0 } }, NULL, 1, has_flatpak_repo },
	{ "flatpak-user-remote", { "flatpak" }, { { { "flatpak" }, build_flatpak_user_remote, 0 } }, NULL, 0, has_flatpak_user_remote },
	{ "bus",
	  { "pc-session-bus" },
	  { { { "dbus-daemon" }, build_dbus_daemon, 0 }, { { "dbus-daemon" }, build_bundle_dbus_daemon, 1 } },
	  NULL, 0, is_session_bus_running },
	{ "user-environment", { "pc-user-environment" }, { { { "sh", "systemctl" }, build_user_environment, 0 } }, NULL, 0, is_user_manager_off },
	{ "keyring", { "gnome-keyring-daemon" }, { { { "gnome-keyring-daemon" }, build_keyring, 0 } }, write_keyring_secret, 0, NULL },
	{ "cups", { "cupsd" }, { { { "cupsd" }, build_cupsd, 0 } }, write_cups_files, 1, NULL },
	{ "cups-queue", { "lpadmin" }, { { { "lpstat", "lpadmin" }, build_cups_queue, 0 } }, NULL, 1, has_cups_queue },
	{ "tray", { "pc-tray" }, { { { "pc-tray" }, build_tray, 1 } }, NULL, 0, NULL },
	{ "notifications", { "pc-notifications" }, { { { "pc-notifications" }, build_notifications, 1 } }, NULL, 0, NULL },
	{ "mpris", { "pc-mpris" }, { { { "pc-mpris" }, build_mpris, 1 } }, NULL, 0, NULL },
	{ "portal", { "pc-portal" }, { { { "pc-portal" }, build_portal, 1 } }, NULL, 0, NULL },
	{ "screen-reader", { "orca" }, { { { "orca" }, build_screen_reader, 0 } }, NULL, 0, is_screen_reader_off },
	{ "sound", { "pipewire" }, { { { "pipewire" }, build_pipewire, 0 } }, write_audio_conf, 0, NULL },
	{ "session-manager",
	  { "wireplumber", "pipewire-media-session" },
	  { { { "sh", "wireplumber" }, build_session_manager, 0 }, { { "sh", "pipewire-media-session" }, build_session_manager, 0 } },
	  NULL, 0, is_pipewire_missing },
	{ "pulse-server", { "pipewire-pulse", "pulseaudio" }, { { { "sh", "pipewire-pulse" }, build_pulse_server, 0 } }, NULL, 0, is_pipewire_missing },
	{ "camera", { "pc-camera" }, { { { "pc-camera" }, build_camera, 1 } }, NULL, 0, NULL },
	{ "audio", { "pc-audio" }, { { { "pc-audio" }, build_audio, 1 } }, NULL, 0, is_audio_left_to_portal },
	{ "x11",
	  { "xwayland-satellite" },
	  { { { "xwayland-satellite", "Xwayland" }, build_satellite, 1 }, { { "xwayland-satellite", "Xwayland" }, build_satellite, 0 } },
	  NULL, 0, NULL },
	{ "tray-x11", { "pc-tray-x11" }, { { { "pc-tray-x11" }, build_tray, 1 } }, NULL, 0, NULL },
	{ "input-method", { "fcitx5" }, { { { "fcitx5" }, build_input_method, 0 } }, NULL, 0, NULL },
	{ "antigravity-ssh",
	  { "sshd", "dropbear" },
	  { { { "sh", "sshd", "ssh-keygen" }, build_antigravity_sshd, 0 },
	    { { "sh", "dropbear", "dropbearkey" }, build_antigravity_dropbear, 0 },
	    { { "sh" }, build_antigravity_install_sshd, 0 } },
	  prepare_antigravity_container, 1, is_antigravity_off },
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
				  0, 0, 0, t->id_base, t->env->is_rootless, 0, -1 };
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
		if (!c.count)
			continue;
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
	round_programs = programs;
	/* Keep Antigravity's authorized_keys and sshd_config fresh even when sshd is already running (the app
	 * may have just updated them via the antigravity command). */
	if (!is_antigravity_off(t))
		prepare_antigravity_container(t);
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
	char text[16];
	read_root_text(t, BASE_FAILED, text, sizeof text);
	int code = *text ? atoi(text) : -1;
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
	struct exec_spec spec = { t->init_pid, t->cgroup_dir, argv, t->envp, "/", 0, 0, 1, 24, 80, t->id_base, t->env->is_rootless, 0, -1 };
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

/* ---- updates (README, "Updates") -------------------------------------------------------------- */

/* The results' folder: the root script writes packages.json, the user's flatpak.json. */
static int prepare_updates_dir(const struct session_target *t)
{
	if (make_dirs_in_root(t->root_fd, "var/lib/pc-containerd", 0755, give_dir_to_container, (void *)t))
		return -1;
	int parent = open_in_root(t->root_fd, "var/lib/pc-containerd", O_PATH | O_DIRECTORY, 0);
	if (parent < 0)
		return -1;
	int failed = mkdirat(parent, "updates", 0755) && errno != EEXIST;
	failed = failed || give_to_user(t, parent, "updates", 0755);
	close(parent);
	return failed ? -1 : 0;
}

int run_updates(const struct session_target *t, int is_upgrade)
{
	static char script[SCRIPT_MAX];
	const struct base_profile *profile = find_base_profile(t->distro);
	struct command c = { .count = 0, .t = t };
	if (!profile || t->env->is_rootless || prepare_updates_dir(t) || build_updates_script(profile, is_upgrade, script, sizeof script))
		return -1;
	add_arg(&c, "/bin/sh");
	add_arg(&c, "-c");
	add_arg(&c, "%s", script);
	int started = run_as(t, is_upgrade ? "upgrade" : "updates", 1, &c);
	struct command user = { .count = 0, .t = t };
	if (!build_user_updates_script(is_upgrade, script, sizeof script)) {
		add_arg(&user, "/bin/sh");
		add_arg(&user, "-c");
		add_arg(&user, "%s", script);
		run_as(t, "updates-user", 0, &user);
	}
	return started ? 0 : -1;
}

void clear_update_state(const struct session_target *t)
{
	int dir = open_in_root(t->root_fd, UPDATES_DIR, O_PATH | O_DIRECTORY, 0);
	if (dir < 0)
		return;
	unlinkat(dir, "state", 0);
	close(dir);
}
