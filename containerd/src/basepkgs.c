#define _GNU_SOURCE
#include "basepkgs.h"

#include <stdio.h>
#include <string.h>

struct base_profile {
	const char *prepare;  /* shell, before the first package command; may be empty */
	const char *refresh;  /* the package lists (and, on Arch, the keyring the packages are checked with) */
	const char *install;  /* the install command, no questions asked, ending where the package names go */
	const char *core;     /* sound: all of it or the run fails */
	const char *optional; /* Mesa, the media drivers, the portal, dconf, the keyring, CUPS: what the repositories do not have is skipped */
	/* Updates (README, "Updates"): a shell command that prints how many packages can be upgraded, after refresh, and
	 * the upgrade itself, no questions asked. */
	const char *count_updates;
	const char *upgrade;
	const char *ssh;      /* OpenSSH server package, installed only on demand for Antigravity */
	const char *is_installed; /* shell test of the package named $p, true when it is installed: only the rest go in */
	/* The screen reader (#34), only for a user who turned it on: Orca, eSpeak NG and speech-dispatcher (all of them
	 * or the run fails), and what makes them speak, tried one by one like the optional packages. */
	const char *reader_core;
	const char *reader_optional;
};

#define STRINGIFY(x) #x
#define TO_STRING(x) STRINGIFY(x)

/* ---- the package managers ------------------------------------------------------------------- */

/* Arch ships its keyring uninitialized (session.c, "pacman-keyring"): the same lock and the same test. */
#define PACMAN_KEYRING                                                                                         \
	"( command -v flock >/dev/null 2>&1 && flock 8\n"                                                      \
	"  export GNUPGHOME=/etc/pacman.d/gnupg\n"                                                             \
	"  [ -f $GNUPGHOME/trustdb.gpg ] && [ -f $GNUPGHOME/pubring.kbx ] && exit 0\n"                         \
	"  mkdir -p -m 700 $GNUPGHOME && chmod 700 $GNUPGHOME && pacman-key --init && pacman-key --populate\n" \
	") 8>/run/pc-pacman-keyring.lock || fail " TO_STRING(BASE_FAIL_KEYS) "\n"

/*
 * Mesa for the host's GPU families, which a container cannot know in advance (the PC can be an Intel laptop, an
 * AMD desktop, a Nvidia card or a virtual machine, and a container moves with the person's backups): every
 * common driver is installed, a few megabytes each besides the shared LLVM. OpenGL and EGL are Mesa's
 * Gallium/DRI drivers (iris, crocus, radeonsi, r600, nouveau, virgl, llvmpipe as the fallback); Vulkan is anv
 * and hasvk (Intel), radv (AMD), nvk (Nvidia), venus (virtual machines) and lavapipe; VA-API is Mesa's for AMD
 * and Nvidia, intel-media-driver for Broadwell and newer Intel and i965 for the older ones, with libva's vainfo to
 * check it (OBS, ffmpeg and the browsers encode and decode video on the GPU through it). libva picks the driver from
 * the render node's kernel driver (i915 and xe: iHD then i965; amdgpu: radeonsi), so LIBVA_DRIVER_NAME is never set.
 * Arch's mesa provides libva-mesa-driver; Fedora 44's mesa-dri-drivers provides mesa-va-drivers. Fedora and openSUSE
 * build Mesa without H.264 and HEVC (patents): those encoders need RPM Fusion's mesa-va-drivers-freeworld or
 * Packman's Mesa, repositories this list never adds. Fedora's own Intel driver is libva-intel-media-driver;
 * intel-media-driver and libva-intel-driver are RPM Fusion's, skipped without it. xdg-desktop-portal is the
 * frontend of the bundle's pc-portal (PcWayland's README, "Portals"): screen sharing (OBS, browsers), Android's file
 * picker, screenshots and printing reach Android only through it. Every family names it the same.
 * libGL.so.1, libEGL.so.1 and libGLESv2.so.2 are glvnd's, which Mesa's GLX and EGL packages do not pull in on Debian:
 * libgl1, libegl1 and libgles2 there (AppImages of Electron and Tauri apps link libGL.so.1, #595). Fedora's
 * mesa-libGL and mesa-libEGL, openSUSE's Mesa-libGL1 and Mesa-libEGL1, Arch's mesa, Alpine's mesa-gl and Void's libGL
 * bring them. dconf is GSettings' backend: without it Android's dark mode, accent, font size and clock never stick
 * (README, "Android's settings"). gnome-keyring and libsecret keep the passwords of VS Code, Chrome and Element (the
 * session unlocks it, README "Keyring"); CUPS lets LibreOffice and Qt apps print through Android (README, "Printing").
 * dbus-user-session (Debian and Ubuntu; the others ship the user's dbus.socket with D-Bus) gives systemd --user its
 * session bus in a container started with systemd, where apps find org.freedesktop.systemd1 on it (README, "systemd");
 * without systemd it changes nothing.
 */

/*
 * The screen reader (#34): Orca reads the apps through the AT-SPI bus (at-spi2-core, which D-Bus starts on the session
 * bus) and speaks through speech-dispatcher, which Orca's python3-speechd starts on demand and which plays through the
 * session's PulseAudio server (PULSE_SERVER, so PipeWire's Android sink). eSpeak NG is its voice: Debian and Fedora
 * ship speech-dispatcher's eSpeak NG module apart (Debian only recommends it, and the install skips recommendations),
 * openSUSE names it speech-dispatcher-module-espeak, the others build it in. setproctitle names Orca's process "orca",
 * so the session sees it running (Debian and Arch already depend on it; Fedora only recommends psutil). dbus-daemon is
 * there for the AT-SPI bus where the distribution's default is dbus-broker. libglib2.0-bin is Debian's gsettings,
 * with which the session tells the toolkits that a screen reader runs.
 */
#define READER_CORE "orca espeak-ng speech-dispatcher"

static const struct base_profile APT = {
	"export DEBIAN_FRONTEND=noninteractive",
	"apt-get update",
	"apt-get install -y --no-install-recommends --no-remove -o Dpkg::Options::=--force-confold",
	"pipewire pipewire-pulse wireplumber",
	"libpipewire-0.3-modules libspa-0.2-modules pipewire-alsa libpulse0 libgl1-mesa-dri libglx-mesa0 libegl-mesa0 "
	"libgl1 libegl1 libgles2 libgbm1 libwayland-egl1 mesa-vulkan-drivers mesa-va-drivers intel-media-va-driver i965-va-driver vainfo "
	"xdg-desktop-portal dconf-gsettings-backend gnome-keyring libsecret-1-0 cups-daemon cups-client dbus-user-session",
	"apt-get -s -o Debug::NoLocking=1 dist-upgrade 2>/dev/null | grep -c '^Inst '",
	"apt-get -y -o Dpkg::Options::=--force-confold dist-upgrade",
	"openssh-server",
	"dpkg-query -W -f='${Status}' $p 2>/dev/null | grep -q 'ok installed'",
	READER_CORE,
	"speech-dispatcher-espeak-ng speech-dispatcher-audio-plugins python3-speechd at-spi2-core dbus-daemon "
	"python3-setproctitle python3-psutil libglib2.0-bin",
};

static const struct base_profile DNF = {
	"",
	"dnf -y makecache",
	"dnf -y --setopt=install_weak_deps=False install",
	"pipewire pipewire-pulseaudio wireplumber",
	"pipewire-alsa pulseaudio-libs mesa-dri-drivers mesa-libEGL mesa-libgbm mesa-libGL libwayland-egl "
	"mesa-vulkan-drivers mesa-va-drivers libva-intel-media-driver intel-media-driver libva-intel-driver libva-utils "
	"xdg-desktop-portal dconf gnome-keyring libsecret cups",
	"dnf -q -C list --upgrades 2>/dev/null | grep -cE '^[^ ]+\\.[^ ]+ +[^ ]+ +[^ ]+$'",
	"dnf -y upgrade",
	"openssh-server",
	"rpm -q --whatprovides $p >/dev/null 2>&1",
	READER_CORE,
	"speech-dispatcher-espeak-ng python3-speechd at-spi2-core dbus-daemon python3-setproctitle python3-psutil",
};

/*
 * An image's archlinux-keyring can be older than the keys that sign today's packages, and every package then fails
 * with "unknown trust". The keyring is updated first, alone, as the Arch wiki says for this case; the rest of the
 * system is upgraded by the first install (-Su with the sound packages, one transaction), so no package ever goes in
 * against an older system: Arch does not support partial upgrades.
 */
static const struct base_profile PACMAN = {
	PACMAN_KEYRING,
	"pacman -Sy --needed --noconfirm archlinux-keyring",
	"pacman -Su --needed --noconfirm",
	"pipewire pipewire-pulse wireplumber",
	"pipewire-alsa libpulse mesa vulkan-intel vulkan-radeon vulkan-nouveau vulkan-swrast vulkan-virtio "
	"intel-media-driver libva-intel-driver libva-utils xdg-desktop-portal dconf gnome-keyring libsecret cups",
	/* pacman -Sy alone would be a partial upgrade: checkupdates (pacman-contrib) syncs a copy of the databases. */
	"if command -v checkupdates >/dev/null; then checkupdates | grep -c .; else echo -1; fi",
	"pacman -Syu --noconfirm",
	"openssh",
	"pacman -T $p >/dev/null 2>&1",
	READER_CORE,
	"at-spi2-core python-setproctitle python-psutil",
};

static const struct base_profile APK = {
	"",
	"apk update",
	"apk add",
	"pipewire pipewire-pulse wireplumber",
	"pipewire-alsa libpulse mesa-dri-gallium mesa-egl mesa-gbm mesa-gl wayland-libs-egl mesa-vulkan-intel "
	"mesa-vulkan-ati mesa-vulkan-nouveau mesa-vulkan-swrast mesa-vulkan-virtio mesa-va-gallium intel-media-driver "
	"libva-intel-driver libva-utils xdg-desktop-portal dconf gnome-keyring libsecret cups",
	"apk version -l '<' 2>/dev/null | tail -n +2 | grep -c .",
	"apk upgrade",
	"openssh-server",
	"apk info -e $p >/dev/null 2>&1",
	READER_CORE,
	"at-spi2-core py3-setproctitle py3-psutil",
};

static const struct base_profile ZYPPER = {
	"",
	"zypper -n --gpg-auto-import-keys refresh",
	"zypper -n --gpg-auto-import-keys install --no-recommends",
	"pipewire pipewire-pulseaudio wireplumber",
	"pipewire-alsa libpulse0 Mesa-dri Mesa-libEGL1 Mesa-libGL1 libgbm1 libwayland-egl1 libvulkan_intel "
	"libvulkan_radeon libvulkan_nouveau libvulkan_virtio libvulkan_lvp Mesa-gallium Mesa-libva intel-media-driver "
	"intel-vaapi-driver libva-utils xdg-desktop-portal dconf gnome-keyring libsecret-1-0 cups",
	"zypper -nq list-updates 2>/dev/null | grep -c '^v '",
	"zypper -n update",
	"openssh-server",
	"rpm -q --whatprovides $p >/dev/null 2>&1",
	READER_CORE,
	"speech-dispatcher-module-espeak python3-speechd at-spi2-core python3-setproctitle python3-psutil",
};

/* Void is not checked against its repository: the sound packages are the ones its handbook names. */
static const struct base_profile XBPS = {
	"",
	"xbps-install -Sy",
	"xbps-install -y",
	"pipewire wireplumber",
	"libpulse alsa-pipewire mesa-dri libEGL libgbm libGL mesa-vulkan-intel mesa-vulkan-radeon mesa-vulkan-lvp "
	"mesa-vaapi intel-media-driver libva-intel-driver libva-utils xdg-desktop-portal dconf gnome-keyring libsecret cups",
	"xbps-install -un 2>/dev/null | grep -c .",
	"xbps-install -yu xbps && xbps-install -yu",
	"openssh",
	"xbps-query $p >/dev/null 2>&1",
	READER_CORE,
	"at-spi2-core python3-setproctitle python3-psutil",
};

/* ---- the distributions ---------------------------------------------------------------------- */

/* The names of images.linuxcontainers.org. The rest of its list (NixOS, OpenWrt, Slackware, BusyBox, ALT Linux,
 * Plamo) have no table: their packages are not these, and the container is left as it came. */
static const struct {
	const char *distro;
	const struct base_profile *profile;
} PROFILES[] = {
	{ "debian", &APT },       { "ubuntu", &APT },       { "mint", &APT },       { "kali", &APT },
	{ "devuan", &APT },       { "fedora", &DNF },       { "centos", &DNF },     { "almalinux", &DNF },
	{ "rockylinux", &DNF },   { "oracle", &DNF },       { "openeuler", &DNF },  { "amazonlinux", &DNF },
	{ "archlinux", &PACMAN }, { "cachyos", &PACMAN },   { "alpine", &APK },     { "opensuse", &ZYPPER },
	{ "voidlinux", &XBPS },
};

const struct base_profile *find_base_profile(const char *distro)
{
	for (size_t i = 0; distro && i < sizeof PROFILES / sizeof *PROFILES; i++)
		if (!strcmp(PROFILES[i].distro, distro))
			return PROFILES[i].profile;
	return NULL;
}

/* ---- the script ----------------------------------------------------------------------------- */

/* Blocking for a request that waits, a quick give-up for the start's background run, which also tries once per
 * start (/run is the container's own tmpfs: it is empty at every start). */
static const char *const LOCKS[] = {
	"command -v flock >/dev/null 2>&1 && { flock -n 9 || exit 0; }\n"
	"[ -e /run/pc-base-packages.tried ] && exit 0\n"
	": > /run/pc-base-packages.tried\n",
	"command -v flock >/dev/null 2>&1 && flock 9\n",
};

/*
 * What the package managers print when a signature cannot be checked (pacman, apt, dnf, zypper, apk, xbps), and when
 * a download fails. A failed step is named by the first that its log shows, else by the step itself. None of them
 * is in the script's own commands, which the log also holds.
 */
#define KEY_ERRORS                                                                                             \
	"unknown trust|marginal trust|PGP signature|could not be looked up remotely|NO_PUBKEY|EXPKEYSIG|KEYEXPIRED|" \
	"BADSIG|is not signed|GPG check FAILED|OpenPGP check|signature verification failed|untrusted signature|"   \
	"signature is not valid"
#define DOWNLOAD_ERRORS                                                                                        \
	"failed retrieving file|failed to synchronize|could not resolve|temporary failure resolving|"           \
	"failed to fetch|failed to download|cannot download|curl error|network is unreachable|"                   \
	"connection timed out|connection refused|temporary error|valid metadata not found"

/* Before set -x: tracing stops before the log is searched, so the search never finds its own command line. */
#define FAIL_FUNCTIONS                                                                                           \
	"fail() { echo $1 >/" BASE_FAILED "; exit $1; }\n"                                                      \
	"fail_for() {\n"                                                                                         \
	"  { set +x; } 2>/dev/null\n"                                                                            \
	"  grep -qiE '" KEY_ERRORS "' /" BASE_LOG " && fail " TO_STRING(BASE_FAIL_KEYS) "\n"                       \
	"  grep -qiE '" DOWNLOAD_ERRORS "' /" BASE_LOG " && fail " TO_STRING(BASE_FAIL_REFRESH) "\n"               \
	"  fail $1\n"                                                                                             \
	"}\n"

/* FNV-1a over a required and an optional list: any change of a name gives a new stamp. */
static int build_lists_stamp(const char *required, const char *optional, char *out, size_t cap)
{
	unsigned long long hash = 14695981039346656037ull;
	const char *const LISTS[] = { required, " ", optional };
	for (size_t i = 0; i < sizeof LISTS / sizeof *LISTS; i++)
		for (const char *c = LISTS[i]; *c; c++)
			hash = (hash ^ (unsigned char)*c) * 1099511628211ull;
	int n = snprintf(out, cap, "%016llx", hash);
	return n < 0 || (size_t)n >= cap ? -1 : 0;
}

/* text is the stamp, with or without its newline. */
static int is_stamp_text(const char *stamp, const char *text)
{
	size_t len = strcspn(text, "\n");
	return len == strlen(stamp) && !strncmp(text, stamp, len) && !text[len + (text[len] == '\n')];
}

/* The sound and the optional lists. */
int build_base_stamp(const struct base_profile *p, char *out, size_t cap)
{
	return build_lists_stamp(p->core, p->optional, out, cap);
}

int is_base_stamp_current(const struct base_profile *p, const char *text)
{
	char stamp[BASE_STAMP_MAX];
	return !build_base_stamp(p, stamp, sizeof stamp) && is_stamp_text(stamp, text);
}

int build_screen_reader_stamp(const struct base_profile *p, char *out, size_t cap)
{
	return build_lists_stamp(p->reader_core, p->reader_optional, out, cap);
}

int is_screen_reader_stamp_current(const struct base_profile *p, const char *text)
{
	char stamp[BASE_STAMP_MAX];
	return !build_screen_reader_stamp(p, stamp, sizeof stamp) && is_stamp_text(stamp, text);
}

/* Only what the container lacks goes in (a container made before a list change gets the new names, #735): the
 * package database is asked first, untraced, and nothing is refreshed when every package is there. The optional
 * packages go all together first, then one by one when the repository lacks a name (apt and dnf refuse the whole
 * transaction for one unknown package). */
int build_base_script(const struct base_profile *p, int is_waited, char *out, size_t cap)
{
	char stamp[BASE_STAMP_MAX];
	if (build_base_stamp(p, stamp, sizeof stamp))
		return -1;
	int n = snprintf(out, cap,
			 "mkdir -p /var/log /var/lib/pc-containerd /run\n"
			 "exec >/" BASE_LOG " 2>&1\n"
			 FAIL_FUNCTIONS
			 "set -x\n"
			 "export HOME=/root PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin\n"
			 "exec 9>/run/pc-base-packages.lock\n"
			 "%s"
			 "rm -f /" BASE_DONE " /" BASE_FAILED "\n"
			 "%s\n"
			 "missing() { m=; for p in \"$@\"; do %s || m=\"$m $p\"; done; echo $m; }\n"
			 "{ set +x; } 2>/dev/null\n"
			 "core=$(missing %s)\n"
			 "optional=$(missing %s)\n"
			 "set -x\n"
			 ": missing: $core / $optional\n"
			 "[ -z \"$core$optional\" ] || {\n"
			 "  %s || fail_for " TO_STRING(BASE_FAIL_REFRESH) "\n"
			 "  [ -z \"$core\" ] || %s $core || fail_for " TO_STRING(BASE_FAIL_INSTALL) "\n"
			 "  [ -z \"$optional\" ] || %s $optional || for p in $optional; do %s $p || echo \"not installed: $p\"; done\n"
			 "}\n"
			 "rm -f /" BASE_TODO "\n"
			 "echo %s > /" BASE_DONE "\n",
			 LOCKS[!!is_waited], p->prepare, p->is_installed, p->core, p->optional, p->refresh, p->install,
			 p->install, p->install, stamp);
	return n < 0 || (size_t)n >= cap ? -1 : 0;
}

/* ---- the screen reader (#34) ----------------------------------------------------------------- */

/* Like the base packages' run, as root in the background: once per start of the container (a run offline tries again
 * at the next start), on the base packages' lock, so the two never run the package manager at once. */
int build_screen_reader_script(const struct base_profile *p, char *out, size_t cap)
{
	char stamp[BASE_STAMP_MAX];
	if (!p || build_screen_reader_stamp(p, stamp, sizeof stamp))
		return -1;
	int n = snprintf(out, cap,
			 "mkdir -p /var/log /var/lib/pc-containerd /run\n"
			 "[ -e /run/pc-screen-reader.tried ] && exit 0\n"
			 ": > /run/pc-screen-reader.tried\n"
			 "exec >/" SCREEN_READER_LOG " 2>&1\n"
			 "fail() { exit $1; }\n"
			 "set -x\n"
			 "export HOME=/root PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin\n"
			 "exec 9>/run/pc-base-packages.lock\n"
			 "command -v flock >/dev/null 2>&1 && flock 9\n"
			 "%s\n"
			 "rm -f /" SCREEN_READER_DONE "\n"
			 "missing() { m=; for p in \"$@\"; do %s || m=\"$m $p\"; done; echo $m; }\n"
			 "{ set +x; } 2>/dev/null\n"
			 "core=$(missing %s)\n"
			 "optional=$(missing %s)\n"
			 "set -x\n"
			 ": missing: $core / $optional\n"
			 "[ -z \"$core$optional\" ] || {\n"
			 "  %s || fail " TO_STRING(BASE_FAIL_REFRESH) "\n"
			 "  [ -z \"$core\" ] || %s $core || fail " TO_STRING(BASE_FAIL_INSTALL) "\n"
			 "  [ -z \"$optional\" ] || %s $optional || for p in $optional; do %s $p || echo \"not installed: $p\"; done\n"
			 "}\n"
			 "echo %s > /" SCREEN_READER_DONE "\n",
			 p->prepare, p->is_installed, p->reader_core, p->reader_optional, p->refresh, p->install, p->install,
			 p->install, stamp);
	return n < 0 || (size_t)n >= cap ? -1 : 0;
}

/* ---- updates -------------------------------------------------------------------------------- */

/* The package managers' part, as the container's root: refresh (not on Arch, where checkupdates does its own),
 * count, and for an upgrade the upgrade and a new count. Flatpak's system installation is counted and upgraded here
 * too; the user's own installation is the user script's. Results go to UPDATES_DIR, read by the daemon. */
int build_updates_script(const struct base_profile *p, int is_upgrade, char *out, size_t cap)
{
	int is_pacman = p == &PACMAN;
	int n = snprintf(out, cap,
			 "mkdir -p /var/log /run\n"
			 "exec 9>/run/pc-updates.lock\n"
			 "command -v flock >/dev/null 2>&1 && { flock -n 9 || exit 0; }\n"
			 "exec >/" UPDATES_LOG " 2>&1\n"
			 "export HOME=/root PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin\n"
			 "d=/" UPDATES_DIR "\n"
			 "fail() { rm -f $d/state; exit 1; }\n"
			 "echo %s > $d/state\n"
			 "f=0\n"
			 "%s\n"
			 "%s%s || f=1\n"
			 "%s%s%s"
			 "n=$(%s); [ -n \"$n\" ] || n=-1\n"
			 "s=0; command -v flatpak >/dev/null && [ -d /var/lib/flatpak/repo ] && "
			 "s=$(flatpak remote-ls --system --updates --columns=application 2>/dev/null | grep -c .)\n"
			 "printf '{\"checked\":%%s,\"packages\":%%s,\"system_flatpaks\":%%s,\"failed\":%%s}\\n' \"$(date +%%s)\" \"$n\" \"$s\" $f "
			 "> $d/packages.json.new && mv $d/packages.json.new $d/packages.json\n"
			 "rm -f $d/state\n",
			 is_upgrade ? "upgrading" : "checking", p->prepare, is_pacman ? ": " : "", p->refresh,
			 is_upgrade ? "{ " : "", is_upgrade ? p->upgrade : "",
			 is_upgrade ? " && { ! command -v flatpak >/dev/null || [ ! -d /var/lib/flatpak/repo ] || "
				      "flatpak update -y --system --noninteractive; }; } || f=1\n" : "",
			 p->count_updates);
	return n < 0 || (size_t)n >= cap ? -1 : 0;
}

/* The user's own Flatpak installation (FLATPAK_USER_DIR), as the user. */
int build_user_updates_script(int is_upgrade, char *out, size_t cap)
{
	int n = snprintf(out, cap,
			 "command -v flatpak >/dev/null || exit 0\n"
			 "d=/" UPDATES_DIR "\n"
			 "f=0\n"
			 "%s"
			 "u=$(flatpak remote-ls --user --updates --columns=application 2>/dev/null | grep -c .)\n"
			 "printf '{\"checked\":%%s,\"flatpaks\":%%s,\"failed\":%%s}\\n' \"$(date +%%s)\" \"$u\" $f "
			 "> $d/flatpak.json.new && mv $d/flatpak.json.new $d/flatpak.json\n",
			 is_upgrade ? "flatpak update -y --user --noninteractive >/dev/null 2>&1 || f=1\n" : "");
	return n < 0 || (size_t)n >= cap ? -1 : 0;
}

int build_ssh_install_script(const struct base_profile *p, char *out, size_t cap)
{
	if (!p || !p->ssh || !*p->ssh)
		return -1;
	int n = snprintf(out, cap,
			 "mkdir -p /var/log /run\n"
			 "(\n"
			 "  fail() { exit $1; }\n"
			 "  exec >/var/log/pc-antigravity-ssh.log 2>&1\n"
			 "  set -x\n"
			 "  export HOME=/root PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin\n"
			 "  exec 9>/run/pc-base-packages.lock\n"
			 "  command -v flock >/dev/null 2>&1 && flock 9\n"
			 "  %s\n"
			 "  %s && %s %s\n"
			 ")\n",
			 p->prepare, p->refresh, p->install, p->ssh);
	return n < 0 || (size_t)n >= cap ? -1 : 0;
}
