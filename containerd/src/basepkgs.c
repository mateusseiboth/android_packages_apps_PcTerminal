#define _GNU_SOURCE
#include "basepkgs.h"

#include <stdio.h>
#include <string.h>

struct base_profile {
	const char *prepare;  /* shell, before the first package command; may be empty */
	const char *refresh;  /* the package lists (and, on Arch, the keyring the packages are checked with) */
	const char *install;  /* the install command, no questions asked, ending where the package names go */
	const char *core;     /* sound: all of it or the run fails */
	const char *optional; /* Mesa, the media drivers and the portal: what the repositories do not have is skipped */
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
 */

static const struct base_profile APT = {
	"export DEBIAN_FRONTEND=noninteractive",
	"apt-get update",
	"apt-get install -y --no-install-recommends -o Dpkg::Options::=--force-confold",
	"pipewire pipewire-pulse wireplumber",
	"libpipewire-0.3-modules libspa-0.2-modules pipewire-alsa libpulse0 libgl1-mesa-dri libglx-mesa0 libegl-mesa0 "
	"libegl1 libgbm1 libwayland-egl1 mesa-vulkan-drivers mesa-va-drivers intel-media-va-driver i965-va-driver vainfo "
	"xdg-desktop-portal",
};

static const struct base_profile DNF = {
	"",
	"dnf -y makecache",
	"dnf -y --setopt=install_weak_deps=False install",
	"pipewire pipewire-pulseaudio wireplumber",
	"pipewire-alsa pulseaudio-libs mesa-dri-drivers mesa-libEGL mesa-libgbm mesa-libGL libwayland-egl "
	"mesa-vulkan-drivers mesa-va-drivers libva-intel-media-driver intel-media-driver libva-intel-driver libva-utils "
	"xdg-desktop-portal",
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
	"intel-media-driver libva-intel-driver libva-utils xdg-desktop-portal",
};

static const struct base_profile APK = {
	"",
	"apk update",
	"apk add",
	"pipewire pipewire-pulse wireplumber",
	"pipewire-alsa libpulse mesa-dri-gallium mesa-egl mesa-gbm mesa-gl wayland-libs-egl mesa-vulkan-intel "
	"mesa-vulkan-ati mesa-vulkan-nouveau mesa-vulkan-swrast mesa-vulkan-virtio mesa-va-gallium intel-media-driver "
	"libva-intel-driver libva-utils xdg-desktop-portal",
};

static const struct base_profile ZYPPER = {
	"",
	"zypper -n --gpg-auto-import-keys refresh",
	"zypper -n --gpg-auto-import-keys install --no-recommends",
	"pipewire pipewire-pulseaudio wireplumber",
	"pipewire-alsa libpulse0 Mesa-dri Mesa-libEGL1 Mesa-libGL1 libgbm1 libwayland-egl1 libvulkan_intel "
	"libvulkan_radeon libvulkan_nouveau libvulkan_virtio libvulkan_lvp Mesa-gallium Mesa-libva intel-media-driver "
	"intel-vaapi-driver libva-utils xdg-desktop-portal",
};

/* Void is not checked against its repository: the sound packages are the ones its handbook names. */
static const struct base_profile XBPS = {
	"",
	"xbps-install -Sy",
	"xbps-install -y",
	"pipewire wireplumber",
	"libpulse alsa-pipewire mesa-dri libEGL libgbm libGL mesa-vulkan-intel mesa-vulkan-radeon mesa-vulkan-lvp "
	"mesa-vaapi intel-media-driver libva-intel-driver libva-utils xdg-desktop-portal",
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

/* The optional packages go all together first, then one by one when the repository lacks a name (apt and dnf
 * refuse the whole transaction for one unknown package). */
int build_base_script(const struct base_profile *p, int is_waited, char *out, size_t cap)
{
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
			 "%s || fail_for " TO_STRING(BASE_FAIL_REFRESH) "\n"
			 "%s %s || fail_for " TO_STRING(BASE_FAIL_INSTALL) "\n"
			 "%s %s || for p in %s; do %s $p || echo \"not installed: $p\"; done\n"
			 "rm -f /" BASE_TODO "\n"
			 ": > /" BASE_DONE "\n",
			 LOCKS[!!is_waited], p->prepare, p->refresh, p->install, p->core, p->install, p->optional, p->optional,
			 p->install);
	return n < 0 || (size_t)n >= cap ? -1 : 0;
}
