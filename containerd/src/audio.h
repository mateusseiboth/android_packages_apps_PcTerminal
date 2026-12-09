/*
 * The containers' sound pipes (README, "Sound"): each container has its own pair in the user's compositor
 * folder, <wayland_root>/<user>/audio/<name>.out (PipeWire's sink writes, the compositor plays it on an
 * AudioTrack of its own) and <name>.in (the compositor writes the microphone, PipeWire's source reads). The
 * daemon makes them before PipeWire starts: PipeWire cannot make them in a folder of the compositor's.
 */
#pragma once

#include "sysops.h"

#define AUDIO_DIR "audio"
#define AUDIO_OUT_SUFFIX ".out"
#define AUDIO_IN_SUFFIX ".in"
/* The folder as the containers see it (mounts.c binds <wayland_root>/<user> on /run/pc-wayland). */
#define AUDIO_DIR_IN_CONTAINER "/run/pc-wayland/" AUDIO_DIR

/* The audio folder (0711) and both FIFOs (0666), owned by owner (the user's system uid); anything else
 * found at their paths is replaced. -1 when one could not be made. */
int make_audio_fifos(const struct sys_ops *ops, const char *wayland_root, unsigned user, const char *name, unsigned owner);
void remove_audio_fifos(const char *wayland_root, unsigned user, const char *name);
