/*
 * Sound and graphics for every new container (README, "Sound and graphics"): PipeWire with its PulseAudio
 * server, the distro's Mesa drivers and xdg-desktop-portal, installed with the distro's own package manager. One table, here, says
 * what each distribution gets; session.c runs the script it builds.
 */
#pragma once

#include <stddef.h>

/* Files in the rootfs. The first is written when the container is created and removed once the packages are in;
 * the second holds the stamp of the list a run installed. A start retries a container that has the first, or whose
 * second is missing or holds another stamp (a container made before the list changed, #735). */
#define BASE_TODO "var/lib/pc-containerd/base-packages.todo"
#define BASE_DONE "var/lib/pc-containerd/base-packages.done"
/* Why the last run failed, as its exit status: the daemon reads it here, since the script runs inside the container
 * and cannot be waited for. Any other failure exits 1 and writes nothing. */
#define BASE_FAILED "var/lib/pc-containerd/base-packages.failed"
#define BASE_LOG "var/log/pc-base-packages.log"

#define BASE_FAIL_REFRESH 10 /* the package lists or the packages could not be downloaded */
#define BASE_FAIL_KEYS 11    /* a signature could not be checked: the container's keyring is out of date */
#define BASE_FAIL_INSTALL 12 /* the package manager refused the sound packages */

struct base_profile;

/* The profile of a distribution (the name images.linuxcontainers.org gives it); NULL when it has none. */
const struct base_profile *find_base_profile(const char *distro);

/* The stamp of the profile's package list (16 hex digits) into out; -1 when it does not fit. It changes whenever a
 * name of the list does. */
#define BASE_STAMP_MAX 17
int build_base_stamp(const struct base_profile *p, char *out, size_t cap);
/* True when text, BASE_DONE's contents with or without its newline, is the stamp of the profile's list today. */
int is_base_stamp_current(const struct base_profile *p, const char *text);

/* The sh script of the profile into out; -1 when it does not fit. A waited script (a request is waiting for it)
 * queues behind another run and always runs; a background one gives up when another runs and tries once per start
 * of the container. It installs only the packages the container lacks, removes nothing, and removes BASE_TODO and
 * writes the stamp to BASE_DONE when the sound packages are in; the optional ones
 * (drivers of GPUs the packages may not name the same everywhere) never fail it. Its log is BASE_LOG; a failure writes
 * its BASE_FAIL_* code to BASE_FAILED. */
int build_base_script(const struct base_profile *p, int is_waited, char *out, size_t cap);

/* Updates of a container's packages (README, "Updates"): UPDATES_DIR holds packages.json and flatpak.json, written by
 * the scripts below, and "state" ("checking" or "upgrading") while the root script runs. */
#define UPDATES_DIR "var/lib/pc-containerd/updates"
#define UPDATES_LOG "var/log/pc-updates.log"

/* The root script that checks (or, with is_upgrade, applies) the updates of the distro's packages and of Flatpak's
 * system installation; -1 when it does not fit. A run while another runs gives up. */
int build_updates_script(const struct base_profile *p, int is_upgrade, char *out, size_t cap);
/* The user's script for its own Flatpak installation. */
int build_user_updates_script(int is_upgrade, char *out, size_t cap);

/* The screen reader of the Linux apps (#34, README "Screen reader"): Orca, eSpeak NG and speech-dispatcher with its
 * eSpeak NG module and the AT-SPI bus, under the distribution's own names, for a container whose user turned the
 * switch on (switches.h). The run writes the stamp of the list to SCREEN_READER_DONE once Orca, eSpeak NG and
 * speech-dispatcher are in; its log is SCREEN_READER_LOG. */
#define SCREEN_READER_DONE "var/lib/pc-containerd/screen-reader.done"
#define SCREEN_READER_LOG "var/log/pc-screen-reader.log"
int build_screen_reader_stamp(const struct base_profile *p, char *out, size_t cap);
int is_screen_reader_stamp_current(const struct base_profile *p, const char *text);
/* The root script, run in the background at a start: it tries once per start of the container, queues behind the base
 * packages on their lock, installs only what is missing and removes nothing; -1 when p is NULL or it does not fit. */
int build_screen_reader_script(const struct base_profile *p, char *out, size_t cap);

/* Shell step that installs the distribution's OpenSSH server package under /run/pc-base-packages.lock (flock 9),
 * logging to /var/log/pc-antigravity-ssh.log; -1 when p has no SSH package or the script does not fit. */
int build_ssh_install_script(const struct base_profile *p, char *out, size_t cap);
