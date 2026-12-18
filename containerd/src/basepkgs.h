/*
 * Sound and graphics for every new container (README, "Sound and graphics"): PipeWire with its PulseAudio
 * server and the distro's Mesa drivers, installed with the distro's own package manager. One table, here, says
 * what each distribution gets; session.c runs the script it builds.
 */
#pragma once

#include <stddef.h>

/* Files in the rootfs. The first is written when the container is created and removed once the packages are in:
 * only a container that has it is retried at its starts (a container made before this existed is left alone). */
#define BASE_TODO "var/lib/pc-containerd/base-packages.todo"
#define BASE_DONE "var/lib/pc-containerd/base-packages.done"

struct base_profile;

/* The profile of a distribution (the name images.linuxcontainers.org gives it); NULL when it has none. */
const struct base_profile *find_base_profile(const char *distro);

/* The sh script of the profile into out; -1 when it does not fit. A waited script (a request is waiting for it)
 * queues behind another run and always runs; a background one gives up when another runs and tries once per start
 * of the container. It removes BASE_TODO and writes BASE_DONE when the sound packages are in; the optional ones
 * (drivers of GPUs the packages may not name the same everywhere) never fail it. Its log is /var/log/pc-base-packages.log. */
int build_base_script(const struct base_profile *p, int is_waited, char *out, size_t cap);
