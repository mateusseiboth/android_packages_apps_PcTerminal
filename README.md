# PcTerminal

Linux containers for LineageOS for PCs, in the spirit of distrobox: install a distribution from
[images.linuxcontainers.org](https://images.linuxcontainers.org), open a shell in it, run its programs on the
Android desktop. Two parts live here:

![Choosing a distribution to install.](docs/screenshots/01-terminal.png)

- **`containerd/`**: `pc-containerd`, a root service in C. It extracts root file systems, runs each container
  in its own namespaces and cgroup, and opens commands in them, with a pseudo terminal when asked. Clients talk
  to it with the JSON lines of [`containerd/PROTOCOL.md`](containerd/PROTOCOL.md).
- **The app** (`core/`, `src/`, `res/`): "Terminal", a Compose app with its own VT100/xterm-256color emulator,
  tabs, and pages to install, manage and watch containers.

This is phase 1. The Wayland compositor that shows the containers' GUI programs is written elsewhere against
the same protocol (`list`, `exec`, `apps`, `icon`).

## Usage

- Open **Terminal**. It opens on the containers page: open a container's shell, install a distribution, manage
  the containers or, for the PC's administrators, open the **Android shell**, also before any container exists.
- **Install a distribution**: pick a distribution and a release (amd64, `default` variant of the image server),
  name the container and install. The app downloads `rootfs.tar.xz`, checks it against the release's
  `SHA256SUMS`, and pc-containerd extracts it. Then the container gets sound and graphics (below, "Sound and
  graphics": one more step, "Installing sound and graphics"). The shell opens when it is done.
- **Linux App Store**: a second launcher entry to find, install, update and remove apps in a container, from
  Flathub and from the container distro's own repositories (apt, dnf, pacman), with optional update notifications
  (below, "App store").
- **Manage containers**: open a terminal (as the person's account or as root), start, stop, rename (stopped
  only), install sound and graphics and delete. While the page is open it shows each running container's memory, CPU, processes and disk.
- **Android shell** (the PC's administrators only): a shell on Android itself, as `adb shell` gives it: the
  `shell` user with adbd's groups. With **Rooted debugging** on in Developer options it opens as root (the su
  domain), as `adb shell` does after `adb root`; the system has no `su`. For a PC without a network
  or a second computer for adb, and for apps such as Termux that do not run in the desktop's Android user.
- **Screen reader for Linux apps** (Settings, off by default): TalkBack does not read the windows of Linux apps, so
  every container installs the Orca screen reader with eSpeak NG and starts Orca with its session (below, "Screen
  reader"). It turns on by itself when TalkBack or another screen reader is on in Android and the switch was never
  set (#34).
- **Linux browser** (Settings, off by default): links that Android apps open (http and https) open in a browser in a
  container, Google Chrome or Firefox in Ubuntu for example (below, "Linux browser").
- **USB devices and drives**: the USB button (or **USB devices** on the first page) lists what is plugged in. Share
  a device with a container (flashrom with a CH341A and phone flashing tools reach it through libusb, the Arduino IDE
  and esptool through its serial port, browsers a FIDO2 key through its HID raw node) or
  give a whole drive to a container (`fdisk`, `dd`, formatting), and take it back (see USB devices and drives).
- Keys: Ctrl+Shift+T new tab, Ctrl+Shift+W close tab, Ctrl+Tab / Ctrl+PageDown and Ctrl+PageUp switch tabs
  (also Shift+Left and Shift+Right, as in Yakuake, when turned on in Settings, the gear button: off by default, so
  programs in the terminal get those keys), Ctrl+Shift+C copy, Ctrl+Shift+V paste, Ctrl+Shift+A select all, Shift+PageUp/PageDown or the mouse wheel
  scroll back. A scroll bar on the right edge shows where the view is in the scrollback: drag its thumb, or click
  the track above or below it to scroll a page. It is hidden when there is no scrollback and on the alternate
  screen. Dead keys (ABNT2 accents) compose. Ctrl and Alt combinations come from the key, not from the language
  the keyboard app types (#468): with Russian or another non-Latin language on, Ctrl+U and Ctrl+C are still
  Ctrl-U and Ctrl-C. The terminal takes them before the input method, which would type the letter of the
  active language instead; Ctrl+Space stays with Android, which switches the language with it.
- Drop-down: F12 brings the window down along the top of the screen (full width, half the height) and sends it
  back, as Yakuake does. It sends the window back only when the terminal is already the front task (focused
  for half a second or more, since the key's own launch also brings it forward); a window behind others comes
  forward. Meta+F12 when the system or another shortcut already has F12; change or remove the key in Android's
  keyboard shortcut settings.
- Mouse: drag to select (double click a word, triple click a line); the selection stays on its text while
  output scrolls. The right button opens a menu with Copy, Paste and Select all; the middle button pastes the
  last selection (the clipboard when nothing was selected yet), as X11's primary selection does. Selecting
  does not replace the clipboard: copy with Ctrl+Shift+C or the menu. Pasted text goes to the program as typed,
  newlines as Enter, wrapped in bracketed paste (`ESC[200~` ... `ESC[201~`) when the program turned it on.
  When the program asks for the mouse (vim, htop, mc: DECSET 1000/1002/1003, SGR 1006), clicks, drags and the
  wheel go to it; hold Shift to select, open the menu or scroll back instead. On the alternate screen (less,
  man) the wheel sends arrow keys. A touchpad's two-finger scroll does the same as the wheel (#679), one line
  per line height the fingers move (one wheel notch per three lines to a program that asks for the mouse). The
  system sends it as a fake finger classified `CLASSIFICATION_TWO_FINGER_SWIPE`; Compose (1.12, trackpad
  gesture handling on by default) hands that to the view as a mouse pointer with `PanStart`, `PanMove` and
  `PanEnd` events and the distance in `PointerInputChange.panOffset`, never as a press and moves, so the
  terminal reads the Pan events. It neither selects nor brings the on-screen keyboard. Touchpad pinches and
  multi-finger swipes are ignored. To see what the terminal receives, `adb shell setprop log.tag.PcTerminalInput
  DEBUG` logs one line per pointer event under the tag `PcTerminalInput` (`setprop log.tag.PcTerminalInput ''`
  turns it off).

Inside a container the person is `<user>` (uid 1000, from the Android user's name, `user` when it has none),
with passwordless `sudo` when the distribution has sudo, and a root shell one click away otherwise. Their
Android storage is their home folder: Android's Download, Documents, Pictures, Music and Movies are
`~/Download`, `~/Documents`, `~/Pictures`, `~/Music` and `~/Movies`, and what a program saves there shows up in
Android (and the other way round). Programs that go by the XDG folders (browsers, file managers, file pickers)
are pointed at those same folders (see Sharing).

## Design

### The daemon

`pc-containerd` is started by init from boot (`containerd/pc-containerd.rc`) and serves
`/dev/socket/pc-containerd`. Every connection is served by a forked process, so a long `create` never blocks
the compositor. The peer is checked with `SO_PEERCRED`: root and the system app (`android.uid.system`) of any
user; **the Android user a request acts for is always `peer uid / 100000`**, never a field of the request.

State lives in the file system, not in the daemon:

- `/data/linux/<userId>/<name>/rootfs` and `config.json` (distro, release, created, user, uid map).
- `<cgroup2>/pc-containers/u<userId>-<name>`: the container's cgroup. A container runs when its group has a
  process whose pid in its own pid namespace is 1 (`NSpid` in `/proc/<pid>/status`); that is its init.

### A running container

`start` (and `exec` on a stopped container) forks a child that joins the container's cgroup and calls
`unshare(CLONE_NEWUSER | NEWNS | NEWPID | NEWUTS | NEWIPC | NEWCGROUP)`. The daemon writes its uid and gid
maps, then the child forks the container's pid 1, which:

1. makes its mounts private and bind-mounts the rootfs on itself,
2. carries out the mount plan (`containerd/src/mounts.c`) below the rootfs, every target resolved inside the
   root (`openat2(RESOLVE_IN_ROOT)`) and mounted through `/proc/self/fd`,
3. `pivot_root`s into it, sets the host name to the container's name,
4. writes the person's account, sudo rule, `/etc/hosts`, `/etc/hostname`, `/etc/resolv.conf` (from the
   network's name servers the app sends), `/run/user` (0755) and `/run/user/<uid>` (0700, owned by its user),
   `/tmp/.X11-unix` (1777, without the last run's `/tmp/.X0-lock` and `X0` socket),
5. becomes a small init: it reaps orphans and, on SIGTERM, sends SIGTERM to everything, waits 5 s and exits
   (the kernel then ends the pid namespace).

`stop` sends SIGTERM to the init, waits, then uses `cgroup.kill`; `delete` stops and removes the folder without
following links or entering other mounts.

`exec` opens `/proc/<init>/root/dev/pts/ptmx` (the container's own devpts, so `tty` inside says `/dev/pts/N`),
gets the other end with `TIOCGPTPEER`, gives it to the command's user and the container's `tty` group, then
forks a child that joins the cgroup and `setns`es into the init's user, mount, pid, UTS, IPC and cgroup
namespaces. That child forks the command (which lands in the container's pid namespace and is adopted by its
init when the child exits), sets its groups from the container's `/etc/group`, its ids, its folder, and
`execve`s it with the `PATH` of its environment. The pty master goes back to the client with `SCM_RIGHTS`; the
daemon keeps nothing. `resize` takes the master back (also by `SCM_RIGHTS`) and sets `TIOCSWINSZ`.

### Memory

init starts every service with `oom_score_adj` -1000 (never killed) unless the service sets its own, and the
containers' processes used to inherit that from the daemon: the kernel's OOM killer never took a Linux program, and a
browser or a build that filled the RAM made Android kill its own apps, SystemUI or the compositor instead.

- **OOM score.** `pc-containerd.rc` sets the daemon to -900 (it serves every terminal and the compositor and stays
  alive). The container's init and every process the daemon starts in a container (shells, `exec`, session pieces,
  autostart, launcher apps) write `CONTAINER_OOM_SCORE_ADJ`, 800, to their own `oom_score_adj` before anything else
  (`containerd/src/cgroup.h`), so whatever they fork has it too. 800 is Android's `SERVICE_B_ADJ`: Linux programs go
  after Android's cached apps and before its previous, home, perceptible, visible and foreground apps. lmkd only kills
  the apps it tracks, so for it nothing changes; the score is for the kernel's OOM killer.
- **Memory limits.** At every start the daemon writes `memory.high` and `memory.max` to `pc-containers` (all
  containers together) and to the container's own group, from `MemTotal`: Android keeps a quarter of the RAM, at least
  1.5 GiB and at most 4 GiB, before `memory.high`, where the kernel slows the containers' programs down and reclaims
  their memory (to zram), and half of that before `memory.max`, where the kernel's OOM killer takes the biggest program
  of the group (`memory.oom.group` stays 0: only that program ends, not the container). An 8 GiB PC: 6 GiB and 7 GiB; a
  16 GiB one: 12 GiB and 14 GiB. Below 1.5 GiB of RAM the limits are half and three quarters of it. Files are written in
  place and only where they exist, so host trials and a kernel without the memory controller are left alone.
- To check on a device: `cat /proc/$(pidof pc-containerd)/oom_score_adj` (-900), the same for a process of a container
  (800), and `cat /sys/fs/cgroup/pc-containers/memory.high`.

### Snap and systemd

There is no systemd in a container, so snapd cannot run. On Ubuntu, apt's `firefox`, `chromium-browser` and
`thunderbird` are only transition packages that install a snap: they failed halfway. Every container that has
`/etc/apt/preferences.d` (Debian, Ubuntu, Mint, Kali, Devuan) gets `pc-no-snapd.pref` at every start
(`containerd/src/container_files.c`), which pins `snapd` to -10 as Linux Mint does, so apt refuses those packages at once
and installs nothing. The file says where to get them, and the install page says it for Ubuntu: Flatpak
(`flatpak install flathub org.mozilla.firefox`, `org.chromium.Chromium`, `org.mozilla.Thunderbird`) or Mozilla's own apt
repository for Firefox. Services that need `systemctl` (Docker, PostgreSQL, sshd) do not start by themselves either;
start them by hand.

### Session

There is no systemd in a container, so the daemon starts the person's session itself
(`containerd/src/session.c`): at every `start` and `exec` it looks at what the container's group runs (the base
name of each process's `argv[0]`) and starts, as the container's user with the default `exec` environment and
the same `setns` path as `exec`, each piece that is not running and whose programs are in the rootfs
(`/usr/local/bin`, `/usr/bin`, `/bin`, `/usr/sbin`, `/sbin`) or, for the session bus, the tray and X11, in the X11 bundle
(below). A distro's own programs come first, except X11: the bundle's Xwayland comes first on every distro. A missing program or a failed start is logged and
skipped; it never fails the request. The pieces land in the container's pid namespace, so its init adopts and
reaps them and they end with the container. A lock on the rootfs keeps two requests from starting a piece twice.
Host trials (`--rootless`) map only container root, so they start no session.

| Piece | Started as | Needs (Fedora / Debian, Ubuntu / Arch) |
| --- | --- | --- |
| system bus (as root) | `/run/pc-x11/bin/pc-system-bus --config-file=/run/pc-x11/share/dbus-1/system.conf --nopidfile --nofork`, on `/run/dbus/system_bus_socket`; not under systemd when the distro has `dbus.socket` | nothing: the X11 bundle |
| Flatpak's system repository (as root, once) | `flatpak remotes --system` while `/var/lib/flatpak/repo` is missing | `flatpak` |
| Flathub for the user (once) | `flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo`, until the user's installation has a remote | `flatpak`, network |
| session bus | `dbus-daemon --session --address=unix:path=/run/user/1000/bus --nofork` | `dbus-daemon` / `dbus-daemon` / `dbus` |
| session bus, else | `/run/pc-x11/bin/dbus-daemon --config-file=/run/pc-x11/share/dbus-1/session.conf --address=unix:path=/run/user/1000/bus --nofork` | nothing: the X11 bundle |
| system tray | `/run/pc-x11/bin/pc-tray`, which shows the apps' tray icons in Android's status bar | nothing: the X11 bundle |
| notifications | `/run/pc-x11/bin/pc-notifications`, the session bus's `org.freedesktop.Notifications`, which shows the apps' notifications in Android | nothing: the X11 bundle |
| media players | `/run/pc-x11/bin/pc-mpris`, which shows the session's MPRIS players as Android media sessions (PcWayland) | nothing: the X11 bundle |
| keyring | `sh -c` with `exec gnome-keyring-daemon --foreground --unlock --components=secrets` and the container's keyring password on stdin (see Keyring) | `gnome-keyring` |
| CUPS (as root) | `cupsd -f`, after copying the bundle's Android backend and description in (see Printing) | `cups` / `cups-daemon` / `cups` |
| Android printer (as root, once) | `sh -c` that waits for `lpstat -r`, then `lpadmin -p Android -E -v android:/ -P /etc/cups/pc-android.ppd` and `lpadmin -d Android` | `cups` with the bundle's backend |
| portal | `/run/pc-x11/bin/pc-portal`, the backend of xdg-desktop-portal: Android's file picker, screenshots, screen sharing, printing, keeping the screen on, Android's look | nothing: the X11 bundle; `xdg-desktop-portal` (a base package, below) for apps to reach it |
| Android's language (as root, when missing) | `localedef -i <ll_CC> -f UTF-8 <ll_CC>.UTF-8`, when glibc lacks the locale and has its sources | `glibc-locale-source` (rarely installed: else C.UTF-8) / `locales` / `glibc` |
| Arch's package keyring (as root, once) | `sh -c` with `pacman-key --init && pacman-key --populate`, as root with `HOME=/root` and a private `/etc/pacman.d/gnupg`, until the keyring has `trustdb.gpg` and a public keyring | `pacman-key` (Arch) |
| sound and graphics packages (as root, until they are in) | `sh -c` with the distribution's script (below, "Sound and graphics"), while the container has `/var/lib/pc-containerd/base-packages.todo` or its `base-packages.done` lacks the stamp of today's list, at most once per start | the package manager and a network |
| screen reader packages (as root, while the screen reader switch is on, until they are in) | `sh -c` with the distribution's screen reader script (below, "Screen reader"), once the sound and graphics packages are done and while `/var/lib/pc-containerd/screen-reader.done` lacks the stamp of today's list, at most once per start | the package manager and a network |
| sound | `pipewire`, which starts `wireplumber` and `pipewire-pulse` | `pipewire`, `wireplumber`, `pipewire-pulseaudio` / `pipewire`, `wireplumber`, `pipewire-pulse` / the same as Debian |
| cameras | `/run/pc-x11/bin/pc-camera`, Android's cameras as PipeWire camera nodes (PcWayland's `x11/pc-camera`; it waits for PipeWire and the bridge, and logs to `/var/tmp/pc-camera.log`) | nothing: the X11 bundle, and PipeWire for apps to see them |
| Android's sound devices | `/run/pc-x11/bin/pc-audio`, Android's outputs and inputs as PipeWire sinks and sources (PcWayland's `x11/pc-audio`). pc-portal starts it itself with its log, so this piece is skipped while the portal is starting in the same round; it starts pc-audio only when the portal already ran without it (it ended, or the portal left because another one serves the bus) or the bundle has no portal. A second pc-audio finds its lock taken and ends | nothing: the X11 bundle, and PipeWire |
| X11 | `/run/pc-x11/bin/xwayland-satellite :0`, running the bundle's Xwayland (glamor, DRI3, GLX: OpenGL apps on the GPU) | nothing: the X11 bundle |
| X11, without the bundle | `xwayland-satellite :0` | `xwayland-satellite`, `xorg-x11-server-Xwayland` / `xwayland` and a built satellite / `xwayland-satellite`, `xorg-xwayland` |
| system tray of old X11 apps | `/run/pc-x11/bin/pc-tray-x11`, the XEmbed tray of display `:0` | nothing: the X11 bundle |
| screen reader (while the switch is on) | `sh -c` that waits for Orca (while its packages go in), the session bus and `pipewire-pulse`, sets GSettings' `screen-reader-enabled` and `toolkit-accessibility`, and runs `orca` (log: `/var/tmp/pc-orca.log`). Started after the sound, under a lock in `/run/user/1000` that Orca keeps, so a second start never runs two | `orca`, `speech-dispatcher`, `espeak-ng` (the screen reader packages) |

- **Sound.** Each container has its own pair of FIFOs, which the daemon makes before every start (`src/audio.c`):
  `/run/pc-wayland/audio/<name>.out` and `<name>.in` (`/data/misc/pc-wayland/<user>/audio/` on Android; 0666, owned
  by the user's system uid; removed with the container or its old name). They must be there before PipeWire:
  its pipe module makes a missing FIFO itself, which it cannot in the compositor's folder, and then loads no sink
  at all. Before it starts PipeWire the daemon writes `/etc/pipewire/pipewire.conf.d/pc-android.conf` (owned by
  container root, 0644): `libpipewire-module-pipe-tunnel` as a sink named `android` (S16LE, 48 kHz, `[ FL FR ]`)
  writing `<name>.out` and as a source named `android-mic` (S16LE, 48 kHz, `[ MONO ]`) reading `<name>.in`, both
  with `priority.session = 3000`, so they are the defaults, and a `context.exec` for `wireplumber` and
  `pipewire-pulse` when they are there (PipeWire starts them once its socket listens; nothing else would order
  them). The compositor plays each container's `.out` on an `AudioTrack` of its own, so Android mixes two
  containers playing at once, and records the microphone into `.in` only while the source reads it (PcWayland's
  README, "Audio"). PulseAudio programs reach `pipewire-pulse` at `/run/user/1000/pulse/native` (`PULSE_SERVER`).
- **Cameras.** The `cameras` piece gives PipeWire apps (browsers through the camera portal, OBS, GNOME's Snapshot,
  anything on libcamera's or PipeWire's camera API) Android's cameras, the built-in ones included. Apps that only open
  `/dev/video*` themselves (V4L2 directly: Cheese without PipeWire, old Skype, `ffmpeg -f v4l2`) do not get Android's
  cameras this way; the `camera` device class (below, "Devices") hands them the UVC `/dev/video*` nodes directly while
  Android is not using that camera.
- **The X11 bundle.** `/system_ext/pc-x11`, bind-mounted read-only at `/run/pc-x11` in every container: Xwayland
  (with glamor, DRI3 and GLX, and its own Mesa with every Gallium driver), xwayland-satellite, xkbcomp with the XKB data, dbus-daemon, pc-tray, pc-tray-x11,
  pc-notifications, pc-portal and pc-screencast (with libpipewire, its client modules, SPA's plugins and
  `share/pipewire/client.conf`, which its launcher points it at),
  each with its libraries and its own `ld.so` (`packages/apps/PcWayland/x11`), so they run on any distro and libc,
  `xdg-open`, a shell script, and the portal's data (`share/xdg-desktop-portal`, pc-portal's D-Bus service, the
  "Android" desktop entry).
  `/run/pc-x11/bin` ends the default `PATH`, which is how the bundle's satellite finds its Xwayland.
- **Links and files to Android.** The bundle's `xdg-open` hands a URL (http, https, mailto) or a file or folder of
  the home to the compositor, which opens it in Android: the default browser, the app of the file's type, Files
  for a folder (PcWayland's README, "Opening links and files"). It is last in `PATH`, so a distro with its own
  `xdg-open` (xdg-utils) keeps it; the default `exec` environment sets `BROWSER=/run/pc-x11/bin/xdg-open`,
  which xdg-utils (when no installed Linux app handles the link or file) and Python's `webbrowser` use. A sign-in
  page an app opens (Electron's "Continue with Google") thus reaches the Android browser, and its redirect to
  `127.0.0.1` comes back to the app over the shared network.
- **System tray.** `pc-tray` is the session's StatusNotifierItem watcher and host: it hands each app's tray icon
  and menu to the compositor (`pc_tray_v1`; PcWayland's README, "System tray"). It waits up to a minute for the
  session bus and, as long as it takes, for the compositor. `pc-tray-x11` does the same for the X11 apps that only
  know the XEmbed tray; it looks for a running X server every 5 seconds and starts none.
- **Notifications.** `pc-notifications` serves `org.freedesktop.Notifications` on the session bus and shows
  each notification in Android through the compositor's bridge, `/run/pc-wayland/bridge` (PcWayland's
  `BRIDGE.md` and README, "Linux notifications"), where each Linux app has its own channel. It waits up to a
  minute for the session bus and, as long as it takes, for the compositor, keeping the notifications
  meanwhile.
- **Portals.** `pc-portal` serves `org.freedesktop.impl.portal.desktop.capivaos` on the session bus for the
  distro's `xdg-desktop-portal` (a base package, below: an older container gets it at its next start; Flatpak
  pulls it in too), which the
  default `exec` environment points at the bundle's backends and `capivaos-portals.conf`
  (`XDG_CURRENT_DESKTOP=CapivaOS`, `XDG_DESKTOP_PORTAL_DIR=/run/pc-x11/share/xdg-desktop-portal/portals`). Flatpak
  apps, Chrome and GTK apps get Android's document picker, print dialog and screenshots, and Android's dark mode and
  accent (PcWayland's README, "Portals"). Secrets need the distro's `gnome-keyring`.
- **Screen sharing.** The portal's ScreenCast gives OBS ("Screen Capture (PipeWire)"), browsers and video calls
  the whole Android screen: once the person agrees in Android's dialog, pc-portal starts the bundle's
  `pc-screencast` with the socket Android sent, and it publishes the screen as a `Video/Source` node in the
  container's PipeWire (the `sound` piece). It ends with the notification's Stop or when the app stops sharing.
  The dmabufs and the socket come from PcWayland (`system_app`): see SELinux in `pc_containerd.te`.
- **Flatpak.** It installs nothing without a system bus, so every container gets one (the bundle's dbus-daemon
  under the name `pc-system-bus`, so the daemon tells it from the session's; services own names as their
  `system.d` files allow; the distro's `system-services` start on demand, as `flatpak-system-helper` and
  `polkitd` do). A person's `flatpak install` goes to their own
  installation, which `FLATPAK_USER_DIR` (default `exec` environment) puts at `/var/lib/flatpak-user`, in the
  container, owned by its user, rather than among their files in their home. Root's environment has no
  `FLATPAK_USER_DIR` (root's flatpak keeps its own user installation in `/root`), and every start gives back to the
  user whatever under `/var/lib/flatpak-user` someone else owns, links themselves and not their targets: files a
  flatpak run as root left there made every `flatpak --user` fail with "Permission denied" (#735). The daemon adds Flathub to the user's installation
  (`flatpak remote-add --user`, once, as the user, when the network is there), so `flatpak install flathub <app>`
  and `flatpak run <app>` work with no sudo, as on a desktop distro: flatpak finds the remote only in the user's
  installation and installs there. The system installation goes through `flatpak-system-helper`, which asks
  polkit. No container has a login session, so polkit never sees the person as an active user and refused every
  system action, a store's refresh included (Bazaar showed a cached Flathub, #626). The daemon writes, at every
  start and only where polkit is installed (Flatpak pulls it in), a rule that allows the container's user every
  Flatpak action but the parental controls override: `/etc/polkit-1/rules.d/49-pc-containerd.rules`, and
  `/etc/polkit-1/localauthority/50-local.d/49-pc-containerd.pkla` for polkit 0.105. The user has sudo without a
  password already, so this grants nothing new. Apps run through bubblewrap in a user namespace of the container's own, so no setuid is needed.
  The menu lists the apps of both installations (`var/lib/flatpak/exports` and
  `var/lib/flatpak-user/exports`) with their icons, following Flatpak's links inside the rootfs.
- **Launcher entries.** `apps` reads the desktop files of the user's XDG data folders: `~/.local/share` (the home is
  Android's storage, so it is read also while the container is stopped; Wine and hand-made entries live there),
  `XDG_DATA_DIRS` (`/usr/local/share:/usr/share`, or what the container's `/etc/environment` sets), then Flatpak's
  exports. The first file of an id wins, so a `Hidden=true` copy in the home hides a system entry. It honors
  `TryExec`, `OnlyShowIn`/`NotShowIn` (the desktop's name is `CapivaOS`, as `XDG_CURRENT_DESKTOP` says: entries
  only for GNOME, KDE and so on are left out) and
  lists, with `"version":2`, `StartupWMClass`, `MimeType`, `Keywords`, `Path`, the actions and the Exec template
  with its field codes (`containerd/src/desktop.c`, PROTOCOL.md "apps"); with `"all":true` also the `NoDisplay`
  entries, which open files. The compositor turns them into launcher entries, jump lists, "Open with" and
  "Uninstall" (PcWayland's README, "Launcher entries").
- **Autostart.** Apps that start with the session (XDG Autostart; Flatpak apps and others ask for it through the
  portal's Background, whose frontend, the distro's `xdg-desktop-portal`, writes `~/.config/autostart/<app>.desktop`)
  run once per run of the container, when it starts (`start`, an `exec` or `provision` that starts it; new
  settings find them started), after the session's pieces (`containerd/src/autostart.c`, `list_autostart_in` in
  `desktop.c`). The daemon reads the `autostart/` folders of `XDG_CONFIG_HOME` (`~/.config`, in the home as the
  menu reads it) and then of `XDG_CONFIG_DIRS` (`/etc/xdg`), both from the container's `/etc/environment` when it
  sets them. The first file of a name wins, so the user's copy replaces a system entry, or turns it off with
  `Hidden=true` or `X-GNOME-Autostart-enabled=false`. Left out: entries that are not `Type=Application` or have no
  `Exec`, `OnlyShowIn`/`NotShowIn` for other desktops (`XDG_CURRENT_DESKTOP=CapivaOS`), a `TryExec` program that is
  missing, `Terminal=true` (no terminal to open), and daemons whose job a piece of the session does or that would
  lock the screen, by program name: `pulseaudio`, `start-pulseaudio-x11`, `pipewire`, `pipewire-pulse`,
  `wireplumber`, `dbus-daemon`, `dbus-launch`, `dbus-broker`, `dbus-broker-launch`, `dunst`, `mako`,
  `notification-daemon`, `snixembed`, `xembedsniproxy`, `Xwayland`, `xwayland-satellite`, `xscreensaver`,
  `light-locker`, `xss-lock` and `xdg-desktop-portal*`. The rest run from one `sh -c` script as the container's
  user, with the default `exec` environment: it makes `/run/user/1000/pc-autostart.started` with noclobber (the
  tmpfs `/run` is new at every start, so only one script of a run goes on), waits up to 15 seconds for the session
  bus and X11 (`/tmp/.X11-unix/X0`), then starts each entry in the background in its `Path` (else the home) with
  `Exec` split by the Desktop Entry quoting rules and the field codes dropped. Their output, and a line for each
  entry started or left out (`pc-autostart: <name>: ...`), goes to the session's log, `/var/tmp/pc-portal.log`,
  which Diagnostics collects. To stop one, remove its file from `~/.config/autostart`, or copy a system entry
  there with `Hidden=true`.
- **No dbus-broker.** It takes its socket from systemd's user instance, which no container runs; started without
  it, it dies and leaves a socket nobody answers ("Connection refused"), worse for programs than no bus. Fedora,
  whose default bus it is, gets the bundle's `dbus-daemon`.

### Sound and graphics

A new container comes ready: PipeWire (with `pipewire-pulse`, so programs that use PulseAudio, Chromium among them,
play too, and `wireplumber`) and Mesa's drivers for OpenGL and EGL, Vulkan and VA-API video decoding. The session
(above) already routes PipeWire to Android; what a distribution's image lacks is the packages, and the creation
installs them (`containerd/src/basepkgs.c`):

| Distributions (images.linuxcontainers.org) | Package manager |
| --- | --- |
| Debian, Ubuntu, Mint, Kali, Devuan | `apt-get install -y --no-install-recommends --no-remove` (non-interactive) |
| Fedora, CentOS, AlmaLinux, Rocky, Oracle, openEuler, Amazon Linux | `dnf -y --setopt=install_weak_deps=False install` |
| Arch, CachyOS | `pacman -Sy --needed archlinux-keyring`, then `pacman -Su --needed --noconfirm` with the packages, after the keyring is made |
| Alpine | `apk add` |
| openSUSE | `zypper -n install --no-recommends` |
| Void | `xbps-install -y` (its names are not checked against its repository) |

NixOS, OpenWrt, Slackware, BusyBox, ALT Linux and Plamo have no table: their packages are not these, and the
container is left as it came. Each profile has the **sound** packages (`pipewire`, the PulseAudio server,
`wireplumber`: all of them or the run fails) and the **optional** ones, tried together and then one by one so a
name a release does not have is only skipped: the PipeWire ALSA and Pulse client libraries, Mesa's DRI/EGL/GBM/GL
libraries with glvnd's `libGL.so.1`, `libEGL.so.1` and `libGLESv2.so.2` that AppImages of Electron and Tauri apps
link (Debian and Ubuntu name them `libgl1`, `libegl1` and `libgles2`, which Mesa's packages do not pull in; #595)
(Gallium: iris and crocus for Intel, radeonsi and r600 for AMD, nouveau, virgl and llvmpipe as the
fallback), the Vulkan drivers (anv and hasvk, radv, nvk, venus, lavapipe) and the VA-API drivers (Mesa's for AMD and
Nvidia, `intel-media-driver` for Broadwell and newer, `i965` for older Intel). Every driver is installed, whatever
the GPU: a container cannot know where it will run (a laptop, a desktop, a virtual machine, a restored backup), each
is a few megabytes, and Mesa's shared LLVM is installed once either way. `xdg-desktop-portal` is optional too: the
frontend that lets apps reach the bundle's pc-portal (screen sharing, Android's file picker, screenshots). Debian's `intel-media-va-driver` is the
free build; the one with the non-free firmware features is `intel-media-va-driver-non-free` (not installed).

**Video on the GPU (VA-API).** OBS ("Hardware (VA-API)" / "FFmpeg VAAPI"), ffmpeg (`-vaapi_device /dev/dri/renderD128`),
kdenlive and the browsers' WebRTC encode and decode through libva. The container already has the host's
`/dev/dri` (mode 0666, mounts.c) and the distro's Mesa; the base packages add the VA-API drivers and libva's
`vainfo` to check them. Nothing in the `exec` environment names a driver: libva picks it from the render node's kernel
driver (`i915`, `xe`: `iHD`, then `i965`; `amdgpu`: `radeonsi`), and the bundle's Mesa paths stay in Xwayland's own
environment. Nvidia on nouveau has no VA-API encoder. The VA-API packages per family:

| Family | Packages | H.264 and HEVC encoding |
| --- | --- | --- |
| Debian, Ubuntu | `mesa-va-drivers`, `intel-media-va-driver`, `i965-va-driver`, `vainfo` | in Mesa (built with every codec); Intel's free build encodes AVC from Broxton on and HEVC from Ice Lake on, the rest needs `intel-media-va-driver-non-free` (Debian non-free, Ubuntu multiverse) |
| Fedora and the RHEL family | `mesa-va-drivers` (from Fedora 44, part of `mesa-dri-drivers`), `libva-intel-media-driver`, `libva-utils`; `intel-media-driver` and `libva-intel-driver` only with RPM Fusion | Fedora's Mesa is built without them (patents): AMD needs RPM Fusion free's `mesa-va-drivers-freeworld`, which the person adds |
| Arch, CachyOS | `mesa` (provides `libva-mesa-driver`), `intel-media-driver`, `libva-intel-driver`, `libva-utils` | in Mesa |
| Alpine | `mesa-va-gallium`, `intel-media-driver`, `libva-intel-driver`, `libva-utils` | in Mesa |
| openSUSE | `Mesa-libva`, `intel-media-driver`, `intel-vaapi-driver`, `libva-utils` | openSUSE's Mesa is built without them (patents): AMD needs Packman's Mesa, which the person adds |
| Void | `mesa-vaapi`, `intel-media-driver`, `libva-intel-driver`, `libva-utils` | in Mesa; Intel's free build has the same limits as Debian's |

No third-party repository is ever added. To check a container: `vainfo` lists `VAProfileH264Main : VAEntrypointEncSlice`
(or `EncSliceLP`) and `VAProfileHEVCMain : VAEntrypointEncSlice` when the GPU can encode them.

How it runs:

- **At creation**, after the root file system is extracted, the app asks `provision` (PROTOCOL.md). The daemon
  starts the container, runs one `sh` script as the container's root (the same text the session's piece runs, built
  by `build_base_script`) and waits for it; the progress page says "Installing sound and graphics". The script logs
  to `/var/log/pc-base-packages.log` in the container.
- **On Arch**, an image's `archlinux-keyring` can be older than the keys that sign today's packages, and every
  package then fails with "unknown trust". The script updates the keyring first, alone (`pacman -Sy --needed
  archlinux-keyring`, the Arch wiki's way), and the first install upgrades the rest of the system in the same
  transaction as the sound packages (`pacman -Su --needed`): no package goes in against an older system.
- **Why it failed**: the script exits 10 when the package lists or the packages could not be downloaded, 11 when a
  signature could not be checked (an old keyring, a missing repository key) and 12 when the package manager refused
  the packages, and writes the code to `/var/lib/pc-containerd/base-packages.failed` (the daemon cannot wait for a
  process inside the container). A failed step is named by its log first: a signature error there is 11 and a
  download error 10, whichever step it was. `provision` answers `provision_offline`, `provision_keys` or
  `provision_refused`, and the app says what to do for each; any other failure is `provision_failed`.
- **The log reaches Diagnostics**: `base_logs` (PROTOCOL.md) gives the last 16 KiB of every container's log, and
  PcDiagnostics puts them in its log zip as `containers/<name>.txt`. The end of the session's portal log
  (`/var/tmp/pc-portal.log`: pc-portal and its screen casts) follows it there, then the camera bridge's log and the
  app store's failed tasks (`/var/tmp/pc-store.log`, see "App store").
- **Without a network, or when it fails**, the container is still created and works. The shell opens as usual, a note says so, and the
  container keeps `/var/lib/pc-containerd/base-packages.todo`: the session's `base-packages` piece runs the same
  script in the background, once at each start of the container, until it works (it removes the file and writes
  `base-packages.done`). A second run is skipped while one still runs.
- **Only what is missing goes in.** The script asks the package database first (`dpkg-query`, `rpm -q
  --whatprovides`, `pacman -T`, `apk info -e`, `xbps-query`) and installs only the packages the container lacks;
  when it lacks none, nothing is refreshed or installed. Nothing is removed: apt runs with `--no-remove`, and
  pacman, dnf, zypper, apk and xbps refuse a conflict rather than remove a package when no one answers. The
  person's own packages stay as they are.
- **When the list changes** (#735), older containers catch up. A successful run writes the stamp of the list it
  installed to `base-packages.done` (a hash of the profile's sound and optional names, `build_base_stamp`). At each
  start the session's `base-packages` piece compares it with today's list: when the file is missing (a container
  made before the packages were installed at creation), empty (written before the stamp) or holds another stamp,
  the same script runs again in the background, once per start, without holding the start, and installs the
  names the container does not have yet (`xdg-desktop-portal`, `dconf`, `gnome-keyring`, CUPS,
  `dbus-user-session` for containers made before them). Once it succeeds the stamp matches and nothing runs
  until the list changes again. **Manage containers > Install sound and graphics** runs the same step now on one
  (it starts a stopped container); PipeWire starts with the session when it ends.

### Android's settings

The containers follow the Android user's language, time zone, dark mode, accent color, pointer size, font size, 12 or
24 hour clock and animations. The
compositor (PcWayland's `SettingsSync`) sends them with `settings` (PROTOCOL.md) at login and whenever one
changes (a configuration change, the time zone broadcast, the pointer scale setting); the daemon keeps them in
`/data/linux/<user>/settings.json` and applies them to the running containers at once and to the others at their
start (`src/settings.c`, `apply_settings` in `src/session.c`):

- **Language.** `LANG=<ll_CC>.UTF-8` (`pt_BR.UTF-8`) for every later `exec` when the container has that locale:
  musl takes any, glibc needs it as a langpack folder (`/usr/lib/locale/pt_BR.utf8`, Fedora's
  `glibc-langpack-pt`) or in `/usr/lib/locale/locale-archive`. When glibc lacks it but has its sources
  (Debian's `locales`, Arch's `glibc`), the session runs `localedef` once as root, and the next program gets it;
  meanwhile, and on a distro without the sources (Fedora: `sudo dnf install glibc-langpack-pt`), programs get
  `C.UTF-8`. Only `LANG` is set: every `LC_*` follows it. Programs already running keep their language.
- **Time zone.** `/etc/localtime` follows Android's zone: a link to the distro's `/usr/share/zoneinfo/<zone>`
  (programs read the zone's name from it) or, on a distro without tzdata, the zone's TZif data taken from Android's
  tzdata (`/apex/com.android.tzdata/etc/tz/tzdata`). It is replaced by a rename, so glibc programs that run see the
  new zone at their next `localtime()`; `TZ` is left unset on purpose, as glibc never looks at the file again
  while `TZ` stays the same. Debian's `/etc/timezone` is rewritten when it exists.
- **Dark mode and accent.** As the container's user, `gsettings set org.gnome.desktop.interface`: `color-scheme`
  (`prefer-dark` or `default`), `accent-color` (the GNOME accent nearest to Android's `system_accent1_500`, by
  hue; slate for a gray), and `gtk-theme` `Adwaita-dark`/`Adwaita` only when it is one of those two (a theme the
  person chose stays). GTK 4, libadwaita and GTK 3 apps follow at once through dconf; without dconf GSettings keeps
  nothing and this does nothing. Qt apps get `QT_QPA_PLATFORMTHEME=gtk3` (with the distro's Qt GTK 3 platform
  theme, they follow GTK's theme; without it Qt ignores the variable).
- **Font size, clock, animations.** `text_scale` (Android's font scale in percent), `clock_24h` and `animations` (off
  with Remove animations or an animator scale of 0) of the `settings` request become `text-scaling-factor`,
  `clock-format` (`24h`/`12h`) and `enable-animations` in `org.gnome.desktop.interface`; animations also go to KDE's
  `kdeglobals` (`[KDE] AnimationDurationFactor`, through `kwriteconfig6` or `kwriteconfig5` when the distro has one).
  PcWayland's `SettingsSync` sends them. New containers get dconf with the base packages (Debian's
  `dconf-gsettings-backend`), without which GSettings keeps nothing.
- **Pointer.** `XCURSOR_SIZE` (24 times Android's pointer scale) for later programs, and `cursor-size` in
  GSettings for GTK. The cursor theme stays the distro's.
- **Window buttons.** The same script, run even before Android sent any setting, puts
  `org.gnome.desktop.wm.preferences button-layout` `appmenu:minimize,maximize,close` in dconf for Flatpak apps,
  unless the person chose another layout (see "GTK apps ... draw their own title bar"). What the script did, with
  the errors of `gsettings` and `dconf`, goes to `/var/tmp/pc-appearance.log` in the container (moved to
  `pc-appearance.log.old` past 32 KB).
- **Fonts.** Android's `/system/fonts` and `/product/fonts` are bound read-only at `/run/pc-fonts/system` and
  `/run/pc-fonts/product`, and at every start, where fontconfig is installed, the daemon writes
  `/etc/fonts/conf.d/99-pc-android-fonts.conf` with those two folders: CJK, emoji and every script render on any
  distro, while the distro's own sans, serif and mono stay first. The first program after that scans them once
  (fontconfig's cache in the home).
- **Desktop.** `XDG_CURRENT_DESKTOP=CapivaOS`, and `XDG_DATA_DIRS` with the distro's folders first, then Flatpak's
  exports and `/run/pc-x11/share`.

The keyboard's repeat delay and rate are the compositor's (`wl_keyboard.repeat_info`, read from Android's
Settings when it starts; PcWayland's README).

### User ids

Container uid/gid `n` (0..65535) is host id `2000000000 + userId * 100000 + n`.

- **Below 2^31, so it has network.** netd routes only uids 0..2147483647 (the `uidrange` of its ip
  rules); a higher uid falls through to the `unreachable` rule. The first plan, ids past every possible
  Android uid (from 2147500000), had no network at all. Android uids are `userId * 100000 + appId`, so the
  containers' range meets them only from Android user 20000 on, which no PC reaches; container ranges fit
  below 2^31 for users 0 to 1473 (`MAX_CONTAINER_USER`).
- **100000 per user, aligned.** The suggested `10000000 + userId * 65536` would land on Android user 100 and
  up, and its ranges would not line up with Android's. With ranges that start on a multiple of 100000,
  `host uid % 100000` (the "app id" netd's eBPF programs look at) is the container uid itself: container root is
  app id 0 and the system accounts below 10000 count as system uids, so they keep network access in Doze,
  battery saver and restricted networking, and are never taken for an installed app with that app id. Container
  uids of 10000 and more do count as app ids (see Limits).

### Sharing

| In the container | From the host | How |
| --- | --- | --- |
| `/home/<user>` | `/data/media/<userId>` | id-mapped mount: MediaProvider's uid and `media_rw` are the container user |
| `/media/<name>` | `/mnt/media_rw/<name>` (vold's USB sticks and SD cards) | id-mapped clone of each volume, attached as drives come and go (see External storage) |
| `/dev/bus/usb/BBB/DDD` | the same node of a USB device the person shared | id-mapped clone of that one node (see USB devices and drives) |
| `/dev/sdX`, `/dev/sdXN` | the nodes of a USB drive given as a whole disk | the same, from `/dev/block` |
| `/run/pc-wayland` | `/data/misc/pc-wayland/<userId>` | bind; `WAYLAND_DISPLAY=/run/pc-wayland/wayland-0` |
| `/dev/dri` | `/dev/dri` | recursive bind (render nodes are 0666) |
| `/dev/snd`, `/dev/fuse` | the same, when present | bind |
| network | the host's | no network namespace, like distrobox |
| `/sys` | the host's | recursive bind, read-only where the kernel allows; cgroup2 of the container's own namespace on `/sys/fs/cgroup` |
| `/proc`, `/dev`, `/dev/pts`, `/dev/shm`, `/dev/mqueue`, `/run` | the container's own | proc, tmpfs, devpts `newinstance`, mqueue |

The storage folder is owned on disk by MediaProvider's uid (from `/data/system/packages.list`) with group
`media_rw`. The daemon (still root in the host namespaces) clones it with `open_tree(OPEN_TREE_CLONE)` and
id-maps it (`mount_setattr(MOUNT_ATTR_IDMAP)`) with a user namespace that maps that uid and gid to the container
user's host id; the container's init attaches it with `move_mount`. Files the container user writes are then
owned by MediaProvider and `media_rw` on disk, as if an Android app had written them. The storage's own folders
(the home itself, Download, Android) belong to the user `media_rw`, and the kernel refuses any write to a file
whose owner an id-mapped mount does not map, so the same namespace also maps uid `media_rw` to itself: a host id
no process of the container has, shown there as `nobody`, and the container user writes through the group (#79).
vold makes the storage folder setgid with group `media_rw`, so what Android writes in it keeps that group. A file
MediaProvider writes in a folder without the setgid bit gets MediaProvider's own gid instead (an app's gid is its
uid). The kernel refuses `chmod` of a file whose group the id-mapped mount does not map (`EOVERFLOW`), and container
root's capabilities do not reach it, so `chmod +x` of an AppImage failed and `sudo dnf install ./file.rpm` did not
find the file (#595). The namespace therefore also maps MediaProvider's gid, to the container's gid 65535: an id
no account or distro uses, so those files can be changed and read by root, and the group gives no access to anyone.
The clone is recursive, so a network share Files has mounted in the storage (`~/mnt/<name>`: CIFS, NFS or FUSE)
comes with it. Those file systems take no id map, and the kernel refuses a recursive map of a tree that holds one,
so the daemon then maps the storage alone and the share stays as Files mounted it (owned by `media_rw`, whose
group the container user has). Before that fallback, a share connected when the container started left the
container without its home: `/home/<user>` was an empty folder of the rootfs and "Open with" a Linux app said
the file was not found.
When the kernel or the file system refuses, the folder is bound as is (see Limits).

The home is Android's storage itself, so there is one set of folders, not a copy. Android names them
`Download` and `Movies`, where the XDG convention says `Downloads` and `Videos`; left alone, a browser in the
container would save into a new `~/Downloads` that Android never looks at. At every start, when the home has no
`~/.config/user-dirs.dirs`, the init writes one that points `XDG_DOWNLOAD_DIR`, `XDG_DOCUMENTS_DIR`,
`XDG_MUSIC_DIR`, `XDG_PICTURES_DIR` and `XDG_VIDEOS_DIR` at `Download`, `Documents`, `Music`, `Pictures` and
`Movies`, and Desktop, Templates and Public at `$HOME` (XDG's "none", so no extra folder appears in Android).
It is written as the container's user (`setfsuid`), since container root is not mapped on the storage. A
`user-dirs.dirs` that already exists, from the distro's `xdg-user-dirs-update` or the person, is kept: delete
it (or edit it) in a container made before this to get the mapping. Files made from the container are not
indexed by Android's MediaStore, so a gallery or music app may take a rescan to list them.
The container writes past MediaProvider's FUSE daemon, which serves the storage to Android apps; the daemon keeps
lookups and attributes for one second and has no writeback cache (device tree,
`patches/packages/providers/MediaProvider`), so Files and other apps see a file a Linux app edited within a
second (#486).

`/data/misc/pc-wayland/<userId>` belongs to the user's system uid (`userId * 100000 + 1000`, the uid the
compositor connects as), mode 0711: the daemon makes it, and puts owner and mode right, as soon as that uid
connects (the compositor starts at login, before any container) and at every container start. The compositor creates `wayland-0` in it with mode 0666, so the container's uids can connect.

### Own home

By default the container's home is Android's storage itself (Sharing, above). A container made with **Separate home
folder** on (`create` with `"own_home":true`, a switch in the app's install page; kept in `config.json`) gets a home of
its own instead:

| In the container | From the host | How |
| --- | --- | --- |
| `/home/<user>` | `/data/media/<userId>/linux/<name>/home` | the id-mapped mount of Sharing, of that folder |
| `/mnt/android` | `/data/media/<userId>` | the same mount as the default home: Download, Documents, Pictures... |

- **Seen from Android.** The folder is in the person's storage, so Android's Files app (and any app with access to
  the storage) shows it at `linux/<name>/home`, for example `/storage/emulated/<userId>/linux/<name>/home`.
  Files the container writes are owned on disk by MediaProvider's uid, as for the default home.
- **Permissions.** The daemon makes `linux` and `linux/<name>` as `media_rw:media_rw` 02775, like Android's own storage
  folders, and `home` owned by MediaProvider's uid with group `media_rw` (02775), at the container's creation and
  at every start. The setgid bit is what vold gives the storage folder: files Android writes in the home (Files, a
  browser's downloads) keep the group `media_rw`. Folders made before it lacked the bit, and get it at the next
  start (#595). The id-mapped mount shows that owner as the container's user, so the home belongs to the account
  (`ls -ld ~` says the user, not `nobody`) and tools that check the home's owner (gpg, ssh, sudo, makepkg) are satisfied.
  Without MediaProvider's uid (the packages list unreadable) the folder belongs to the container user's host id. With
  a kernel that refuses the id map the folder is bound as is and `media_rw`'s group (a supplementary group of the
  account) gives the write access.
- **First start.** A home that is still empty gets a copy of the distro's `/etc/skel` (`.bashrc`, `.profile`), made
  as the container's user. The XDG folders keep the distro's names (`Downloads`, `Videos`); Android's folder names
  are written only into the default home (`user-dirs.dirs`).
- **`PC_STORAGE`.** The exec environment names where Android's files are in the container: `/home/<user>` by default,
  `/mnt/android` with an own home. PcWayland's bridge (the bundle's `xdg-open`, the file chooser and screenshot portal,
  drag and drop, copy and paste of files, "Open with") takes paths under that folder to Android's storage; files in
  an own home are not under it and are reached from Android by `linux/<name>/home`.
- **Rename and delete.** `rename` moves the folder to `linux/<new name>` (refused with `exists` when that folder is
  there); `delete` removes the container and leaves `linux/<name>/home` in the storage, since it holds the person's
  files: a container made again with the same name and the switch on finds them. Remove the folder from Android's Files app.
- **Backup** (`export`/`import`) saves the container's root file system only: the own home stays in the storage and an
  imported container is made with the default home.
- The home's apps (`~/.local/share/applications`, `apps`) are read from that folder.

### External storage

Every running container shows the drives Android sees under `/media/<name>`, read-write for the person's
account. `<name>` is what vold names the mount (`/mnt/media_rw/<name>`): the file system UUID (`1234-ABCD`),
or `public:<major>,<minor>` for a volume without one. The labels are not in the mount table, so they are not
used. `/media` is an empty tmpfs of the container (a step of the mount plan, optional), so a distro's own
`/media` is not touched.

- **Ownership.** vold mounts vfat and exFAT volumes as `root:external_storage` with mode 0770 (`fmask=0007`), and
  an ext4 one is `media_rw:media_rw`. Each is cloned with `open_tree` and id-mapped
  (`mount_setattr(MOUNT_ATTR_IDMAP)`, the same `make_idmap_userns` as the home) so that whoever owns the volume's
  root folder is the container user: the account owns the files and can write them. The folder in `/media` is made
  with the ids of the container's root: that tmpfs belongs to its user namespace, where Android's root has no id.
  The kernel (7.x, `kernel/pc`) has `FS_ALLOW_IDMAP` in vfat, exfat, ext4 and ntfs3, all built in
  (`pc.config`), so every file system vold mounts takes the id map. An ext4 drive keeps its own owners: only
  files of root show as the account, the rest as `nobody`. Container root is not mapped, so it cannot write
  (the same as in `/home`): use the account.
- **Fallback.** When the kernel refuses the id map the volume is bound as it is, and access comes from the
  group: host gid `media_rw` is mapped into every container's user namespace (as gid 65536, past the 65536
  ids of the range) and `exec` makes it a supplementary group of the commands. The volumes' mode gives that
  group read and write, so the account reaches them without owning the files. Containers started before this
  change do not have the gid and need a restart.
- **Plug and unplug without a restart.** Mount propagation cannot carry the id map: a mount that propagates
  into a container is a new clone of the host's, without the id map, and would show as `root:media_rw` with
  no access. Umount propagation does not reach a clone of the volume itself either (it goes to the copies of
  the parent's mounts). So the daemon watches the mount table instead: a watcher process polls
  `/proc/self/mountinfo` (it signals every change with `POLLPRI`) and, for each running container, compares
  the volumes below `/mnt/media_rw` with the mounts below `/media` in `/proc/<init>/mountinfo`. New volumes
  are cloned, id-mapped and attached from a child that entered the container's mount namespace with `setns`
  (`move_mount` of the detached clone onto `/media/<name>`, made below the container's root with
  `openat2(RESOLVE_IN_ROOT)`); gone ones are detached with `MNT_DETACH` and their folder removed. A container
  start does the same sync once it is up. Syncs take `flock` on `/mnt/media_rw`, so a start and the watcher
  do not repeat each other. It needs no change to Android's mount propagation: init makes `/` shared and
  vold's mounts reach the daemon as they reach everything else.
- **Unplug.** The clone is a mount of its own, private (nothing mounted below it in the container reaches vold),
  so vold's `umount` of `/mnt/media_rw/<name>` never sees it as busy and is not blocked by programs in the
  container. The watcher detaches the clone right after (lazily: files still open keep working until closed
  and then the drive is let go). Between vold's unmount and the detach, which is milliseconds, the container
  still holds the file system.
- **Host trials** (`--rootless`, `--root`) have no external storage: no `/media`, no watcher.

### Devices

**Linux gets the hardware Android has** (owner's decision, 2026-12-29). Every container gets every class of host device
below by default, each attached as an id-mapped clone of the host's node (the mechanism of "USB devices and drives") or,
for the GPUs, bound whole at the start, and the watcher attaches and detaches the nodes as devices come and go
(uevents of usb, input, hidraw, tty, video4linux, media, sound, misc, kfd). Each class can be turned off per container
on the Terminal's manage page (`container_devices`, kept under `devices` in the container's `config.json`); a class
off takes the nodes away at once, but the GPU, bound at the start, at the next start. `kvm`, `kfd`, `uinput`, `tun` and
the game controllers also follow the per-user switches of the Devices page (all on by default): a node is given when
both are on.

| Class | Nodes | Notes |
| --- | --- | --- |
| `gpu` | `/dev/dri` whole: every GPU's `cardN` and `renderDN` | ueventd makes them 0666, so they are bound as they are; Vulkan, OpenGL, VA-API and DRM leases |
| `kfd` | `/dev/kfd` | ROCm and PyTorch on AMD GPUs (#545); 0666 on the host |
| `kvm` | `/dev/kvm` | QEMU, libvirt, the Android emulator |
| `usb` | `/dev/bus/usb/BBB/DDD` of every USB device but mass storage | libusb, flashing tools, phones (adb, fastboot), SDRs, scanners; plugged in and out; in every running container at once |
| `serial` | `/dev/ttyUSBN`, `/dev/ttyACMN` | Arduino, esptool, PlatformIO, minicom, modems |
| `hidraw` | `/dev/hidrawN` of USB and Bluetooth devices | FIDO2 keys in browsers, DualSense and Steam Controller features, keyboard and mouse tools |
| `input` | `/dev/input/eventN` and `jsN` of game controllers, joysticks and wheels | keyboards, mice and touch screens are not given: Android's input stays Android's |
| `uinput` | `/dev/uinput` | Steam Input, virtual controllers; Android gets the devices it makes |
| `tun` | `/dev/net/tun` (Android's `/dev/tun`) | for a network namespace the container makes itself (podman's pasta, slirp4netns) |
| `camera` | `/dev/videoN`, `/dev/mediaN`, `/dev/v4l-subdevN` | UVC webcams and libcamera sensors; V4L2 lets one program stream at a time, so while Android's camera HAL streams the camera a Linux app gets `EBUSY`, and the other way round |
| `alsa` | `/dev/snd/*` (cards' `controlC`, `pcmC`, `hwC`, `timer`, `seq`) | **off by default**, see below |

**Sound.** Android's audio HAL opens the cards' PCM devices itself and keeps them open while anything plays, and ALSA
gives a playback or capture device to one opener at a time. Raw access therefore takes the card away from Android while
a Linux program has it (no Android sound, or a broken route after it lets go) and fails while Android has it; worse, a
distro's WirePlumber opens every card it can at login, so with raw access on, a container would take Android's sound at
every start. Full sound for Linux is PipeWire instead: the session's PipeWire plays and records through the compositor's
pipes (Session), and every output and input of Android (speaker, headphones, HDMI, Bluetooth, USB audio, microphones)
appears there as the route Android picks; one PipeWire node per Android device is PcWayland's and PcSound's work. The
`alsa` class is for the rare tool that needs a card itself (a USB audio interface Android does not use, MIDI through the
sequencer) and is off unless the person turns it on for that container. `/dev/snd` is bound at every start as before,
whose nodes stay unopenable (0660 system:audio) without the class.

**Security.** With every class on, a Linux program has the same power over the devices as Android's own system: it can
read any USB device and detach Android's driver from it (a keyboard, the Bluetooth adapter, a phone), send raw HID
reports, make input devices that type into Android (`uinput`), use the camera (Android's camera indicator does not
show for it), run GPU and compute work, and start virtual machines. The containers' processes run as the person's own
Linux user and the nodes are the person's, so this is the person's choice, not another app's: no Android app can reach
the nodes, and the switches of each container take them away. The microphone stays behind the compositor (Session).

### USB devices and drives

The USB class above gives every device but mass storage to every running container. Two ways remain to give a
container hardware by hand, for storage: a storage device to one container at a time (`usb_share`), and a whole drive
(`disk_share`). The Terminal app lists both (`usb_list`, `disk_list`, PROTOCOL.md; a device that is not storage shows as
in every container) and starts a stopped container before it shares.

- **The mechanism.** A container cannot `mknod`, and Android's nodes belong to root and a group the container does
  not have (`root:usb 0660`, ueventd's). For each node the daemon takes `open_tree(OPEN_TREE_CLONE)` of the node's
  own mount (only device nodes are accepted), id-maps the clone with the same `make_idmap_userns` as the storage so
  that the node's owner and group show as the container's user, and a child that entered the container's mount
  namespace attaches it with `move_mount` at the same path below `/dev` (`containerd/src/sysops_nodes.c`; the
  folders and the file are made as the root of the container's range, as for `/media`). Only that node is given
  and the node on the host is never touched, so there is no owner or mode to put back: the clone is detached
  (`MNT_DETACH`, a program that has the node open keeps it until it closes it) and the file removed. Under a folder
  bound whole from the host (`/dev/snd`, `/dev/dri`) the clone goes over the host's node, which is taken as the mount
  point by `O_PATH` (never opened) and never removed: only the empty file the daemon made is. The kernel's
  tmpfs takes id maps (`FS_ALLOW_IDMAP` in `mm/shmem.c`), and container root, whose capabilities cover ids it
  maps, can open the node too (`sudo`).
- **A USB device** (`usb_share`): the node `/dev/bus/usb/BBB/DDD` at the same path, readable and writable by the
  container's user, which is what libusb opens. libusb also lists `/sys/bus/usb/devices`: the container's `/sys` is
  the host's, recursively and read-only, so that is there already (sysfs attributes are world readable) and there
  is nothing to add. **Sharing ends when the device is unplugged**; a device plugged back has a new address and
  is shared again, by the person (the app lists it again by its address, so a new request is a new decision). It
  also ends when the container stops (its mount namespace goes away) and on `usb_unshare`. The device's serial ports
  (`/dev/ttyUSBN` of usb-serial adapters, `/dev/ttyACMN` of CDC ACM boards) and HID raw nodes (`/dev/hidrawN`) go with
  it at the same paths: the daemon walks the device's sysfs folder (links not followed, four levels: interface, port,
  `tty`, node) for folders with those names and a `dev` attribute. The Arduino IDE, esptool, PlatformIO and minicom
  upload and talk through the port, and browsers reach FIDO2 keys through hidraw. `usb_unshare` and the watcher take
  them back with the device. A device with a mounted
  disk of Android's, or a disk held by a container, is refused (`busy`): that is the drive case. A container with the
  USB class off refuses it (`disabled`); a device that is not storage comes back with the next sync while the class is
  on, so `usb_unshare` only lasts for storage.
- **A drive as a whole disk** (`disk_share`): the app has vold let go first (`StorageManager.unmount`, with
  `MOUNT_UNMOUNT_FILESYSTEMS` in the manifest and in `etc/privapp-permissions-pcterminal.xml`, as PcDisks does),
  waits until no volume of the disk is mounted, and only then asks the daemon, which refuses a disk whose device
  number (or a partition's) is in its mount table (`busy`). The container gets `/dev/sdX` and `/dev/sdXN`,
  readable and writable by its user. The two systems never have the same file system mounted: Android has none
  while the disk is held (the app unmounts a volume that is mounted again meanwhile, say from Settings), and
  `disk_unshare` refuses while the container has a file system of the disk mounted (a FUSE mount: `fuseblk` on
  `/dev/sdX1`).
- **Giving it back.** `disk_unshare` removes the nodes; the app then mounts the volumes it unmounted
  (`StorageManager.mount`). It also happens when the container stops or the daemon says nobody holds the disk any
  more: `DiskReturnService` looks at `disk_list` every 3 s while a drive is with Linux (the daemon cannot ask vold
  to mount: vold has no socket and `vdc` has no such command), keeps the list of volumes in the app's preferences and
  stops when none is left. A drive that was unplugged is only forgotten: vold mounts it by itself when it is
  plugged in again.
- **Unplug and clean-up.** The watcher (the process that also keeps `/media`) now also listens to the kernel's uevents
  (`NETLINK_KOBJECT_UEVENT`, the subsystems of Devices and block, waits until they are quiet and looks once more 1.5 s later,
  because ueventd removes the node meanwhile). It finds the nodes whose device went away by their link count:
  the clone keeps the node's inode, which is unlinked when ueventd removes the node (`stat` of
  `/proc/<init>/root/dev/...`, link count 0), and detaches them. For a disk that is held it also attaches the
  partitions that appeared. A request tells the watcher through a marker file in `/data/linux` (inotify), and every
  change of the nodes takes `flock` on `/data/linux`.
- **Partition tables.** `BLKRRPART` needs the real root, so `fdisk`'s "re-reading the partition table failed" is
  expected in a container. The watcher does what udev does: it keeps an inotify watch (`IN_CLOSE_WRITE`) on the node
  of each held disk and, when a program closed it after writing, reads the table (`BLKRRPART` on the host's node);
  the kernel's uevents then make the new partitions appear in the container. Not while a partition is in use.
- **`mount` in the container.** The kernel lets a user namespace mount only file systems that opt in, so `mount` of
  ext4, FAT or NTFS on `/dev/sdX1` does not work there, `mkfs`, `fsck` and `dd` do, and `ntfs-3g`, `exfatfs` and
  other FUSE drivers mount (`/dev/fuse` is shared). Host trials (`--rootless`) share nothing (`unsupported`).

### Gamepads, KVM and the VPN

Switches per Android user, all on by default but the screen reader, kept in `/data/linux/<userId>/features.json` and
set with the daemon's `features` request (the Devices page of Terminal, and Settings for the screen reader; PROTOCOL.md). The device switches go together
with each container's classes (Devices).

- **Game controllers.** The input devices of the host that have a button from `BTN_JOYSTICK` to the end of
  `BTN_GAMEPAD` (read from `/sys/class/input/inputN/capabilities/key`; keyboards, mice and touch screens have
  none) give their `/dev/input/eventN` and, when the kernel has the joydev driver, `/dev/input/jsN` to every
  running container, as the USB nodes are given: an id-mapped clone of the node, so the container's user owns it
  and SDL, Steam, RetroArch and libinput open it. The container's `/sys` is the host's, so they find the device's
  name and ids there. The watcher listens to the input subsystem's uevents and attaches a controller plugged in
  later and detaches one that was unplugged, by the link count of the node, as for USB. Android reads the
  same device at the same time (evdev has more than one reader), so its buttons still act in Android while a game
  uses them. `start` attaches the nodes too. Hosts without controllers attach nothing.
- **KVM.** `/dev/kvm`, when the host has it, in the same way: owner and group show as the container's user, so
  QEMU, libvirt's session mode, the Android emulator and Waydroid-like tools open it without a `kvm` group. The host
  node's mode is kept (`ueventd.rc` decides it).
- **ROCm, virtual input devices, network tunnels.** The same clone for `/dev/kfd` (AMD's compute device: ROCm and
  PyTorch on AMD GPUs, #545; the render nodes are shared already, and the device's `ueventd.rc` makes it 0666),
  `/dev/uinput` and Android's `/dev/tun`, which the container sees as `/dev/net/tun` (ueventd names misc devices after
  their sysfs folder). They are on like the others (Devices, "Security"): a program with `uinput` makes keyboards, mice
  and controllers that Android gets too (Steam Input's remapping needs it), and `tun` is only useful in a network
  namespace the container makes itself (podman's pasta, slirp4netns), since the containers share Android's network and
  their root cannot make an interface there. A host without `/dev/kfd` (no AMD GPU) shows the switch disabled.
- **VPN.** See "Network and VPN".
- **Terminal and TalkBack/BackTalk.** The terminal view exposes the screen as text with the cursor as the selection
  (`ui/Accessibility.kt`, `ScreenText`), and speaks changes itself (`ScreenAnnouncer`): typed or erased characters at
  once, the character the cursor passes over, and new output lines once the output pauses 150 ms (at most 40 lines,
  only lines that changed). Nothing is computed while no accessibility service is on.
- **Screen reader** (#34). "Screen reader for Linux apps" in Terminal's Settings, off by default. When on, every
  container gets Orca, eSpeak NG and speech-dispatcher from the next start or exec on, and its session starts Orca:
  - Packages (`basepkgs.c`, `build_screen_reader_script`): the distribution's own names, in the background as
    root, once the sound and graphics packages are done, queued on their lock, at most once per start (offline, the
    next start tries again), log `/var/log/pc-screen-reader.log`, and the stamp of the list in
    `/var/lib/pc-containerd/screen-reader.done`. Debian, Ubuntu: `orca`, `espeak-ng`, `speech-dispatcher`,
    `speech-dispatcher-espeak-ng` (only recommended, and the install skips recommendations),
    `speech-dispatcher-audio-plugins`, `python3-speechd`, `at-spi2-core`, `dbus-daemon`, `python3-setproctitle`,
    `python3-psutil`, `libglib2.0-bin`. Fedora and its family: the same names but the audio plugins and gsettings
    (in `glib2`). Arch: `orca`, `espeak-ng`, `speech-dispatcher`, `at-spi2-core`, `python-setproctitle`,
    `python-psutil`. Alpine: `py3-` for the Python ones. openSUSE: `speech-dispatcher-module-espeak` for the
    voice module. Void: the Arch list with `python3-`. Orca, eSpeak NG and speech-dispatcher must all go in; the
    rest is tried one by one. Nothing is removed when the switch goes off.
  - Orca (the `screen-reader` piece of `session.c`, as the user, after the sound): it waits for Orca to be there (up
    to 30 minutes while the packages go in), for the session bus and `pipewire-pulse`'s socket (30 s), sets GSettings'
    `org.gnome.desktop.a11y.applications screen-reader-enabled` and `org.gnome.desktop.interface
    toolkit-accessibility` (AT-SPI's `IsEnabled` follows them), and runs `orca`, logging to `/var/tmp/pc-orca.log`.
    A lock in `/run/user/1000` that Orca keeps open means a second start or exec never runs a second Orca. Orca
    starts speech-dispatcher through `python3-speechd`, and speech-dispatcher plays eSpeak NG through
    `PULSE_SERVER`, so through PipeWire's Android sink like every other app (Sound, above). D-Bus starts the AT-SPI
    bus (`at-spi-bus-launcher`) when Orca or an app asks for it.
  - Apps: with the switch on, every exec and the session get `QT_ACCESSIBILITY=1`,
    `QT_LINUX_ACCESSIBILITY_ALWAYS_ON=1` (Qt 5 and 6), `ACCESSIBILITY_ENABLED=1` (Chromium, Electron) and
    `GNOME_ACCESSIBILITY=1` (Firefox) (`runtime.c`), also handed to `systemd --user` in a container with systemd. GTK 3
    and 4 reach AT-SPI by themselves.
  - Keys: Orca gets them from `org.freedesktop.a11y.KeyboardMonitor`, which PcWayland serves in each container
    (`x11/pc-a11y`, started by D-Bus), and TalkBack stays quiet over that container's windows (PcWayland's README,
    "Screen readers").
  - Following Android (`ScreenReaderFollower`, `core/.../LinuxScreenReader.kt`): while TalkBack, BackTalk or any
    spoken-feedback accessibility service is on and the person never set the switch, the app turns it on: before an
    install (so the new container's first start installs it), when the Terminal opens, and when the network watch
    starts (at unlock and from PcWayland's launcher entries), so containers made before get it at their next start.
    Setting the switch by hand, or finding it on already, ends this for good (`linux_screen_reader_chosen` in the
    `settings` preferences).

### Network and VPN

The containers share the host network (no network namespace) and their uids are no app's, so no app VPN covers
them: before this, their traffic left through the physical network even while a VPN was up, and the app wrote the
physical network's name servers because a VPN's (Tailscale's `100.100.100.100`) only answers inside the tunnel.

Now they **follow the active VPN by default**, like Android apps, and the person can let them bypass it. The
Terminal app reads the active network (`ConnectivityManager.activeNetwork` when it has `TRANSPORT_VPN`: its netd id
from the network handle, `netId << 32 | 0xcafed00d`, and its name servers) and sends it with `start` and `network`
(`NetworkPolicyService` watches the VPN and the default network and sends it again at each change; it starts at unlock for the signed-in user, again when the Terminal or a launcher entry of PcWayland opens, runs only while the user has a container, and stops itself after the last one is deleted). When the switch
says follow, the daemon gives the containers' uid range to that network with netd's `ndc network users add`, the call
ConnectivityService makes for the users of a VPN, and takes it from the previous VPN's network with `remove`; the
traffic of the range then matches the VPN's ip rules and leaves through the tunnel. The name servers come from the
network the containers actually use: the VPN's when followed, the physical network's otherwise (the logic of #262,
now per policy). A rule that netd refuses leaves the containers on the physical network with its name servers.
`network.json` keeps what was applied together with the boot id, so rules lost at a reboot are added again. The
switch is `vpn` (`follow` or `bypass`) in the `features` request and a toggle on the Devices page of the app.

### Launches

`exec` with `"track":true` (no pty) is a launch the daemon follows: the compositor sends it for apps opened from the
launcher, so an app that dies while it opens can be reported. The entering child forks a supervisor inside the
container's namespaces (`pc-launch`), which forks the command with its stderr on a pipe, keeps the last 4 KiB of it,
waits for the command and writes `{"state":"exited","status":N,"signal":S,"elapsed_ms":T,"stderr":"..."}` and a
newline to a record of the host, `/data/linux/<userId>/launches/<id>` (root's, 0600, opened by the daemon before the
`setns`; records older than an hour are removed at the next launch). The supervisor then reads on and throws away what
the command's children still write, so none gets SIGPIPE, and ends when they let go. The reply to `exec` carries the
record's id as `launch`, and on the same connection, when the command ends within 120 s, an event
`{"id":N,"event":"exit","pid":P,"status":1,"signal":0,"elapsed_ms":800,"stderr":"..."}` follows (`pid` is the
reply's). The compositor shows "<app> closed while opening" when the event comes before the app's first window
maps, with the stderr's last line. `launch_status` reads a record later (or waits up to 10 s for it). A tracked
launch should have a connection of its own: the connection waits for the event. The apps' `apps` entries also say
`multi_window` (`SingleMainWindow=false` in the desktop file): a second click may open a second copy.

### App changes

`watch_apps` (PROTOCOL.md) keeps a connection open and sends `{"id":N,"event":"apps_changed","name":"debian","reason":"files"}`
when the desktop files a container's launcher entries come from may have changed, so the compositor reads `apps` again
instead of polling (PcWayland's `AppWatch`). The daemon's process for that connection (`appwatch.c`, `handle_watch_apps`)
puts an inotify watch on each `applications/` folder that `apps` reads for every running container: the home's
`~/.local/share/applications` (or `XDG_DATA_HOME`'s), `XDG_DATA_DIRS`' (`/usr/local/share/applications`,
`/usr/share/applications`), and Flatpak's exports, `/var/lib/flatpak/exports/share/applications` and
`/var/lib/flatpak-user/exports/share/applications` (the user installation is there, `FLATPAK_USER_DIR`, not in
`~/.local/share/flatpak`). Each folder is opened as `apps` opens it, through the rootfs or the home with `inroot.h`,
and the watch goes on the open folder (`/proc/self/fd/N`), so a link in a container never points it at a host folder. A
folder that does not exist yet (no Flatpak app installed, no user entry) is waited for on its nearest parent, and
watched once it appears. A `.desktop` file that is created (a link from Flatpak), renamed into place (dpkg, rpm),
written or removed, or a folder that goes away, makes an event; the changes of one container within 500 ms make one.
Containers without an own home share Android's storage as home, and share its watch: each gets the event. Every
second the daemon looks for containers that started (`"reason":"started"`, watched from then on) or stopped or were
deleted (`"reason":"stopped"`). The watch ends when the client hangs up.

### Updates

`updates` with `"check":true` runs, in a running container and in the background, a check of the distro's packages as
root (`apt-get update` and a simulated `dist-upgrade`, `dnf list --upgrades`, `checkupdates` on Arch (pacman-contrib:
a plain `pacman -Sy` would be a partial upgrade), `zypper list-updates`, `apk version -l '<'`, `xbps-install -un`) and of
Flatpak's system installation, and as the user of the user's own Flatpak installation (`basepkgs.c`,
`build_updates_script`). Results go to `/var/lib/pc-containerd/updates/packages.json` and `flatpak.json` of the rootfs
(`state` holds `checking` or `upgrading` while the root script runs; a start forgets it), and every `updates` reply
reads them: `packages`, `system_flatpaks`, `flatpaks` (null when unknown), `checked` (Unix time) and `failed`.
`upgrade` applies them (`apt-get dist-upgrade`, `dnf upgrade`, `pacman -Syu`, `zypper update`, `apk upgrade`,
`xbps-install -u`, `flatpak update` of both installations), starting a stopped container; the log is
`/var/log/pc-updates.log`. The Terminal app decides when to check (once a day for running containers, when the person
turned it on) and shows the notification with its Update action (below, "Linux updates"). A run while another runs
gives up.

### Keyring

New containers get `gnome-keyring` and `libsecret` with the base packages. There is no login whose password PAM could
hand over, so the session's `keyring` piece runs `gnome-keyring-daemon --foreground --unlock --components=secrets`
with a password of the container's own on stdin: 32 random bytes in hex, made at the first start in
`/var/lib/pc-containerd/keyring/secret` of the rootfs (the folder 0700 and the file 0600, the container's user's; it
goes with the container's backups). `--unlock` makes the login keyring with that password the first time and unlocks
it at every later start, so VS Code, Chrome, GitHub Desktop and Element find `org.freedesktop.secrets` unlocked, and
the Secret portal (PcWayland's `capivaos-portals.conf`) uses it too. The secret is as safe as `/data/linux`: Android's
device key, not the user's credential (see Limits). A person who changes the login keyring's password gets the
keyring's own prompt again.

### Printing

Apps that print through CUPS (LibreOffice, Qt, GTK without the portal) get a printer named Android. New containers
get CUPS with the base packages (Debian: `cups-daemon`, `cups-client`; Debian and Ubuntu also get `dbus-user-session`,
see systemd). When `cupsd` is in the rootfs, the session's
`cups` piece runs `cupsd -f` as root (no systemd starts it), after copying PcWayland's backend from the X11 bundle,
`/run/pc-x11/lib/cups/backend/android` on the host side, to `/usr/lib/cups/backend/android` (0700, the container's
root's: CUPS refuses a backend root does not own, and the bundle's files show as nobody) and writing
`/etc/cups/pc-android.ppd`, a description that takes PDF as it is (`cupsFilter2 "application/pdf
application/vnd.cups-pdf 0 -"`, A4 and Letter). The `cups-queue` piece then waits for `lpstat -r` and runs, once,
`lpadmin -p Android -E -v android:/ -P /etc/cups/pc-android.ppd` and `lpadmin -d Android`. The backend is
PcWayland's (contract for it: run with no arguments it prints `direct android "Android" "Android printing"`; run
as `android job user title copies options [file]` it reads the PDF from the file or stdin and hands it to Android's
print dialog the way the Print portal does, then exits 0, or 1 when the compositor cannot be reached). Without the
backend in the bundle, cupsd still runs for the person's own network printers.

### Microphone

`container_options` keeps, per container, `microphone`: `allow` (the default: Linux gets the microphone as Android's
apps do), `ask` or `deny`, in `config.json`,
and `list` shows it. The Terminal's manage page sets it; PcWayland's `MicIn` reads it from `list` before it opens
Android's microphone for that container's `android-mic` source: `ask` shows its question the first time and saves the
answer with `container_options`, `deny` gives silence.

### systemd

`container_options` with `"systemd":true` (the Terminal's "Start with systemd", off by default) makes systemd the
container's init from its next start, for services that need `systemctl` (Docker, PostgreSQL, sshd, user services
started by hand). The daemon gives the container's group to the container's root (`cgroup.procs`,
`cgroup.subtree_control`, `cgroup.threads` and the folder: systemd's delegation) and makes `pc-session` below it, which
the processes the daemon starts (shells, `exec`, session pieces) join, since cgroup v2 keeps processes out of a group
whose controllers its children use. The init does its setup as always, then `execve`s `/usr/lib/systemd/systemd` or
`/lib/systemd/systemd` as `/sbin/init` with `container=pc-containerd`; a rootfs without systemd keeps pc-init. The
daemon finds systemd in `init.scope` (it looks in the groups below the container's), `stop` sends it SIGRTMIN+3
(signal 37, systemd's halt; SIGTERM makes it re-execute itself) and then `cgroup.kill`. The session's bus piece is
left out when the distro has `dbus.socket`, as systemd starts the distro's own bus. The containers still share
Android's network, so units that configure the network (networkd, resolved's stub on port 53) fail harmlessly.

**The user's manager.** With systemd as init, the session also gets `systemd --user` for the container's user (uid
1000), when the distro has `user@.service`: apps that ask for `org.freedesktop.systemd1` on the session bus (Tauri apps
such as Patina panic without it), user units and `systemctl --user` need it, and with no logind nothing would start it.
The `user-manager` piece (as root, `session.c`, `USER_MANAGER_SCRIPT`; it ends at once while `user@1000.service` runs):

- gives `user-runtime-dir@1000.service` a drop-in whose start and stop do nothing (`/bin/true`): it would mount a new
  tmpfs on `/run/user/1000` and hide the sockets the session's pieces have there, and the init already made that
  folder, the user's, 0700;
- gives `user@1000.service` a drop-in with `XDG_RUNTIME_DIR=/run/user/1000` and
  `DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus`, which `pam_systemd` sets only for a logind session;
- masks (a link to `/dev/null` in `/etc/systemd/user`) the user units of what the session's pieces run themselves:
  `pipewire`, `pipewire-pulse` and `wireplumber` (the sound piece writes the Android sink), `pulseaudio`, and
  `gnome-keyring-daemon` (the keyring piece unlocks it with the container's password), sockets and services;
- waits until systemd answers (`systemctl is-system-running` says anything but offline, at most 90 s), runs
  `systemctl daemon-reload` when it wrote a drop-in, and `systemctl start user@1000.service`.

When the distro has the user's `dbus.socket` (Fedora and Arch with D-Bus; Debian and Ubuntu with
`dbus-user-session`, one of the base packages since 2026-12-29; an older container gets it at its next start),
the session bus is the one the user's
manager serves at `unix:path=/run/user/1000/bus`, and systemd registers `org.freedesktop.systemd1` on it. The `bus`
piece then waits up to 30 s for that socket and steps aside when it appears; only when it does not (the manager did
not start) it runs our `dbus-daemon` as before. The session's pieces (notifications, portal, tray, media players,
keyring, sound devices, cameras) already wait for the bus, so they connect to systemd's. Without `dbus-user-session`
on Debian or Ubuntu, `systemd --user` runs but never joins our bus, so `org.freedesktop.systemd1` is still missing
there. The bus piece counts as running only for a `dbus-daemon` without `--system` (or a `.../system.conf`
configuration) in its arguments (`has_group_program_without` in `cgroup.c`), so a system bus that a container or a
person runs is never taken for the session's. The `user-environment` piece (as the user) then waits for the manager (at most 90 s) and hands it the
session's environment with `systemctl --user import-environment` (`DISPLAY`, `WAYLAND_DISPLAY`, `XDG_SESSION_TYPE`,
`XDG_CURRENT_DESKTOP`, `XDG_DATA_DIRS`, `XDG_DESKTOP_PORTAL_DIR`, `XDG_RUNTIME_DIR`, `DBUS_SESSION_BUS_ADDRESS`, the Qt
variables, `XCURSOR_SIZE`, `PULSE_SERVER`, `BROWSER`, `PC_STORAGE`, `FLATPAK_USER_DIR`, `LANG`, `PATH`), so user units
reach the compositor, X11 and the sound server. Without the systemd option nothing changes: our `dbus-daemon` serves
the session bus and there is no `systemd --user`.

### Backup and restore

Manage containers has **Back up** on each stopped container and **Restore a backup** under the list. Back up opens
Android's document picker (`ACTION_CREATE_DOCUMENT`, suggested name `<container>-<yyyymmdd>.tar.zst`), where the person
chooses the folder; the app opens that document and hands its fd to the daemon with `export`. Restore opens the
picker for a file, asks for the new container's name and hands the fd to `import`.

- **Format.** A tar (ustar, pax records for long names and big sizes, hard links, symbolic links) compressed with
  zstd (level 3, with a checksum), the container's ids as they are inside it (host ids minus the range's base).
  The first entry after the root is `.pc-backup.json` (`format`, `name`, `distro`, `release`, `user`, `created`);
  `import` reads it, takes it out of the rootfs and makes the container again. Device nodes and sockets are left out.
  The tar writer is `tar_write.c`, the zstd glue `backup.c` (libzstd, `shared_libs` in `Android.bp`, whose
  visibility `external/zstd` has to give to this package).
- **Stopped containers only** (`running` otherwise): a running rootfs changes under the reader.
- **Progress and cancel.** Both reply with `progress` events (tar bytes and entries so far). The Cancel button sends a
  line on the same connection (`cancel`); the daemon polls its client's socket between entries and 64 KiB chunks, and
  stops with `cancelled` when the client sent anything or hung up. A cancelled or failed export has its document
  deleted by the app; an import removes what it made.
- **Import** decodes in a child process into a pipe that `extract_tar` reads (the same code as `create`), into a
  container of a temporary name (`import-<pid>`), and renames it once the archive's metadata is valid; a stream that
  ends early or does not decode is `bad_archive`, a name in use is `exists`.
- Not saved: extended attributes and file capabilities (`ping` may need `setcap` again), because `tar.c` does not read
  them either. The backup does not include `/media` or the person's `/home` files kept in Android's storage (the
  home is a bind mount of Android's storage, not part of the rootfs).

### Input methods

With Fcitx5 installed in a container (`fcitx5` with the engines a language needs: `fcitx5-unikey` or `fcitx5-bamboo`
for Vietnamese, `fcitx5-mozc`, `fcitx5-chinese-addons`, `fcitx5-hangul`...), its session starts it once, as the
container's user (an `input-method` piece of `session.c`, `fcitx5 --replace`). Ubuntu's im-config would start it only
in an X session, which this is not (#734). Its Wayland frontend binds PcWayland's `zwp_input_method_v2`, and the text
fields of Wayland apps then go to Fcitx5 instead of Android's keyboard; stopping Fcitx5 gives them back.

The exec environment of such a container also sets `QT_IM_MODULE=fcitx` (Qt 5 has no text-input of that version and
Qt 6 not always) and `XMODIFIERS=@im=fcitx` (X11 apps, through XIM); `GTK_IM_MODULE` stays unset, so GTK 3 and 4 use
Wayland's text-input, which reaches Fcitx5 through the compositor. Without Fcitx5 none of this is set or started.
Chromium, Chrome and Electron apps on Wayland need `--enable-wayland-ime --wayland-text-input-version=3` on their
command line (Chrome: `chrome://flags`, "Wayland text-input-v3"; Electron apps: their `.desktop` Exec or a flags file).
IBus is not served: its Wayland frontend speaks `zwp_input_method_v1`, which PcWayland does not offer.

### Window buttons

GTK apps (Firefox, GNOME apps) draw their own title bar, and GNOME's default `button-layout` shows only close. The
compositor handles minimize and maximize, so at every start (after `write_user_dirs`, in the container's init)
`write_button_layout` gives them `appmenu:minimize,maximize,close`. What decides in GTK's sources (checked in
`gdk/wayland/gdkscreen-wayland.c` and `gtk/gtksettings.c` of GTK 3.24, `gdk/wayland/gdksettings-wayland.c` and
`gtk/gtksettings.c` of GTK 4):

- GTK 3 and GTK 4 (4.14 to 4.20 checked) read `org.gnome.desktop.wm.preferences button-layout` from GSettings when
  that schema is installed (through the settings portal instead when running sandboxed, which a container is not),
  and answer `gtk-decoration-layout` with it at XSETTING priority, above `settings.ini` (which loads at DEFAULT
  priority). GTK 4's development branch after 4.20 reads it only through the portal, which a container does not
  have, so `settings.ini` counts there and in any GTK without the schema.
- So two layers are written, and neither replaces something the person has: `~/.config/gtk-3.0/settings.ini` and
  `~/.config/gtk-4.0/settings.ini` get `gtk-decoration-layout=...` under `[Settings]` unless the key is there (as
  the person, `setfsuid`, like `user-dirs.dirs`; other keys of the file stay), and, when
  `/usr/share/glib-2.0/schemas/org.gnome.desktop.wm.preferences.gschema.xml` exists, the schema's default is set with
  `99-pc-containers.gschema.override` (written once, then `glib-compile-schemas` runs from the init, which waits for
  it, at most 30 s). A schema default works with any GSettings backend (dconf, or none installed: GLib's memory
  backend), and what the person set in dconf, or with GNOME Tweaks, still wins. Debian, Ubuntu, Fedora and Arch
  install `glib-compile-schemas` with GLib, and each later schema install compiles the override in again.
- A distro whose GLib has no `glib-compile-schemas` still has the `settings.ini` layer.
- Flatpak apps (Google Chrome from the store) reach neither layer: inside the sandbox `XDG_CONFIG_HOME` is
  `~/.var/app/<id>/config` and the schemas are the runtime's. GTK 3 there asks the settings portal for `org.gnome.*`
  only; pc-portal answers `org.freedesktop.appearance`, so GTK falls back to GSettings with the runtime's default
  (`appmenu:close`), at XSETTING priority, above any `settings.ini`. An app with dconf access reads the person's
  dconf (Chrome's manifest: `GSETTINGS_BACKEND=dconf`, `--talk-name=ca.desrt.dconf`, `~/.config/dconf:ro`), so the
  appearance script of "Android's settings" also writes `button-layout` there as a value, at every start and
  settings change: with `gsettings set`, or `dconf write` when the container has no schema for it. It replaces
  only no value, ours or GNOME's default `appmenu:close` (read with `dconf read`, as GSettings answers its default
  when it runs without dconf), so a layout the person chose stays. It is one value for the whole container, so an
  app installed while the container runs has it too.
- `gsettings set` exits 0 even when the value does not land (GLib's memory backend without
  `dconf-gsettings-backend`, or no `dconf-service` on the session bus), so the script reads the layout back with
  `dconf read`, which opens the database file without the bus. When it is missing, the database is compiled
  without the bus: every value the script sets (layout, dark mode, theme, accent, cursor, font size, clock,
  animations) is also written to the keyfile `~/.config/dconf/user.d/50-pc-appearance`, the person's current
  values are dumped next to it as `00-dump` (`dconf dump /` with a profile of only `user-db:user`, so the distro's
  defaults are not copied in), and `dconf compile ~/.config/dconf/user ~/.config/dconf/user.d` writes the
  database, ours winning as the later file. A database that cannot be dumped is left as it is; one that does not
  exist yet is made from our keyfile alone. New processes read the new database; a running app sees it after a
  restart.
- Still without the buttons: Flatpak apps with no dconf access (GLib's keyfile backend,
  `~/.var/app/<id>/config/glib-2.0/settings/keyfile`) and GTK 4 Flatpak apps, which take the portal's answer and,
  for a key it lacks, GTK's built-in `menu:close`; those need pc-portal's Settings to answer
  `org.gnome.desktop.wm.preferences button-layout` (PcWayland).

### The app

`core/` is plain Kotlin, tested on the host: the terminal emulator (`core/.../terminal/`: UTF-8 decoder, DEC-style
escape parser, screen with scrollback and alternate screen, SGR colors, modes, key encoding, snapshots), the
protocol client (`ContainerClient`, generic over the platform's fd type), the image index, names, tabs, the
launch decision and formats. `src/` wires Android: `LocalSocket` with fd passing, the download (`xz-java` decodes
the image into a pipe for the daemon), the pty reader thread, and Compose drawing (a `Canvas` with the platform's
monospace font).

The scroll bar is `ui/Scrollbar.kt`: `ScrollbarGeometry` maps the scroll offset to the thumb (its length is the
visible share of all lines) and a drag back to an offset; the bar is drawn in the theme's `onSurface`, so it follows
the light and dark themes.

Selection and the mouse: every line has a number that it keeps while output scrolls it into the scrollback
(`Terminal.firstLineNumber`), so a selection (`TextSelection`, in `core/.../terminal/TextSelection.kt`) is two
points in those numbers and is resolved into cells and text (`TextSelector`: words, wrapped lines, wide
characters) when it is drawn or copied. `MouseEncoder` writes the X10 and SGR mouse reports. In `src/`,
`ui/Mouse.kt` sends each gesture to the program or to the selection, `ui/TerminalMenu.kt` is the right button's
menu and `TerminalClipboard` uses Android's `ClipboardManager`.

The app runs as `android.uid.system` (platform signed, privileged) because pc-containerd only answers that uid.

Drop-down mode (`DropDown.kt`): at its first start the app registers a custom input gesture
(`InputManager.addCustomInputGesture`, F12, or Meta+F12 when F12 is refused) that starts `RunActivity`, once, so
a change made in Android's settings stays. That launch comes with `ACTION_MAIN`, which `runRequested` ignores,
and `MainActivity` takes it as the toggle: a focused window goes to the back (`moveTaskToBack`), any other comes
to the front and `AppTask.moveTaskTo` lays it along the top of the display, inside the system bars
(`placeDropDown` in `core/`). The window keeps its caption bar.

Settings: the gear button opens the app's own settings (`ui/SettingsPage.kt`), kept in the `settings` shared
preferences: Shift+Left and Shift+Right as tab keys (`SHIFT_TAB_SHORTCUTS` in `ui/Keys.kt`), and whether programs may
read the clipboard (below, off by default). It also has the daemon's screen reader switch ("Screen reader for Linux
apps", see Gamepads, KVM and the VPN).

Operating system commands (`Terminal.OSC_COMMANDS`, payloads in `core/.../terminal/Osc.kt`): 0 and 2 set the title;
**7** (`file://host/path`, sent by bash's and zsh's prompt helpers, fish and vte.sh) keeps the shell's folder, and a new
tab opens there (`exec` with `cwd`); **8** marks hyperlinks (`ls --hyperlink`, gcc, systemd tools, delta): the cells keep a
link id (`TerminalLine.links`, at most 4096 addresses kept), the text is underlined, and Ctrl+click opens `http`,
`https` and `mailto` addresses in Android (Shift+Ctrl+click while a program takes the mouse); **52** sets the clipboard
from base64 (vim's and neovim's OSC 52 providers, tmux `set-clipboard`, also over SSH), and answers a query (`?`) only
when the Settings switch allows reading. An OSC string longer than 1 Mi characters is dropped, not cut.

Terminal apps: a Linux app whose desktop entry says `Terminal=true` (htop, vim, mc) opens from the launcher in a new
tab. The compositor starts `RunActivity`, an alias of `MainActivity` guarded by the signature permission
`org.lineageos.pcterminal.permission.RUN`, with `ACTION_RUN` and the container, the argv and the folder
(`MainActivity.runRequested`); the same extras through `MainActivity` itself are ignored, since it is exported for
the launcher. The tab runs the command with a pty (`exec` with `argv` and `cwd`) and closes when it ends.

### App store

**Linux App Store** ("Loja de apps Linux") is a second launcher entry of the same APK (`store/StoreActivity`, its own
task and icon): Flathub's apps, installed with flatpak, and the apps of the container distro's repositories, installed
with its package manager, in one of the person's containers. It does nothing until it is opened, and its update
notifications are off until the person turns them on.

- **Layout** ("Shelves", `store/StoreApp.kt`, `store/StorePages.kt`; Material 3 with the system's colors, light and
  dark): a slim navigation rail (**Explore**; **Installed**, with a badge counting the Flathub apps with an update
  plus one for the distro's packages) and the page on a lighter sheet. The top bar has the search (Explore searches
  on Enter, Installed filters while typing), the source filter (**All sources**, **Flathub**, `<Distro> (<tool>)`,
  shown when the container has a distro the store knows) and the container chip (distro mark, name and release; a
  menu with more than one container). Under it, the setup notice (flatpak missing: "Install it"; with the distro
  filter it hides, since the distro's packages still work).
  - **Explore**: a featured carousel (the first 5 of Flathub's `trending`, arrows, dots, a turn every 8 s; the
    background is the icon's main color, `RemoteImages.findAccent`; the app's first screenshot when the window is
    wide), category tiles (Flathub's 10 categories, each with its own hue and icon) and shelves of large cards
    (Popular, New and updated, then one per category; as many cards as fit one row, loaded when the shelf first
    shows) with source badges and the installed or update state. **See all** and a tile open the whole list (30 per
    page, more as it scrolls). With the distro filter, Explore shows a search hint and only the shelf apps the
    distro has too.
  - **Search** shows Flathub's results and, below, the distro's apps Flathub did not list (with both, Flathub's part
    grows with Show more). A Flathub app the distro also has gets both badges.
  - **App page**: a hero (icon, name, verified mark, developer, summary, badges) with the main action for the chosen
    source (Install; Open and Remove; Update for Flathub) or the running task with its bar and Stop, and a
    **Source** box listing each source with its version and download size; picking one sets what the buttons do.
    The page opens on the source the app is installed from, else the filter's, else Flathub. Below: tiles (download
    size, size on disk, verified, license), screenshots, About (three paragraphs, Show more) and facts (version,
    developer, app id or package, where it installs, website).
  - **Installed**: the updates card on top (how many and from where, Check again, Update all, one row per Flathub
    app with "old → new" and Update, the distro's packages as one row with their count and Update, and the
    notifications switch), then "From Flathub" (Open, a menu with Remove) and "From `<Distro> (<tool>)`" (the
    distro's desktop apps; terminal apps have no Open).
- **Sources.** Flathub (below) and the container's distro (`core/.../flatpak/DistroScripts.kt`, run by the same
  runner). The distro is read from the container's `/etc/os-release` (`ID`, `ID_LIKE`) and the tools it has: apt
  (Debian, Ubuntu and their derivatives), dnf (Fedora, RHEL and CentOS families), pacman (Arch and derivatives);
  other distros have no second source. Every query runs with `LC_ALL=C` and inside `$( )`, so no tool sees a
  terminal; dnf's queries run as root (its metadata is root's cache, the one the daemon's update check fills).
  Only package names `isPackageName` accepts and query words `cleanQuery` keeps reach a script, quoted.

| What | apt | dnf | pacman | As |
| --- | --- | --- | --- | --- |
| search | `appstreamcli search` when the container has it (apps only: `desktop-application`, `console-application`), else `apt-cache search` | the same, else `dnf search` | the same, else `pacman -Ss` | user (dnf: root) |
| an app's page | `apt-cache show --no-all-versions`, `dpkg-query -W` | `dnf repoquery --qf` (version, sizes, url, summary; dnf 5 and 4 tag names), `rpm -q` | `pacman -Si`, `pacman -Q` | user (dnf: root) |
| installed apps | the owner of each `/usr/share/applications/*.desktop` (not `NoDisplay`/`Hidden`): `dpkg-query -S` | `rpm -qf` | `pacman -Qo` | user |
| install | `apt-get install -y -o APT::Status-Fd=1`, after `apt-get update` when it fails | `dnf -y install` | `pacman -S --needed`, `-Syu` when it fails (no partial upgrades) | root |
| remove | `apt-get remove --autoremove -y` | `dnf -y remove` | `pacman -Rns` | root |
| open | the entry's `Exec` (field codes removed) with `nohup setsid`, as for flatpak | | | user |

  Without AppStream data the plain search leaves out libraries, headers, bindings, translations and data packages
  (`lib*`, `*-dev`, `python3-*`, `*-data`...). AppStream data comes with the distro's `appstream` package (apt fetches
  it with `apt update`), Fedora's `appstream-data` and Arch's `archlinux-appstream-data`; `appstreamcli get` also
  tells which of the shelves' Flathub apps the distro has (its component id, or `<id>.desktop`), 12 per shelf, one
  lookup at a time. An installed app's icon is the PNG its entry names (hicolor 128 px or so, else `pixmaps`), read
  through pc-containerd's `icon` (`ContainerClient.icon`, `RemoteImages.containerKey`); else Flathub's icon for a
  reverse-DNS entry id, else a package placeholder in the distro's color.
- **Progress and Stop.** apt reports itself (`dlstatus` while downloading, the first half of the bar; `pmstatus`
  while dpkg works, the second); dnf and pacman draw "n/m ... p%" lines (`DistroProgress`). **Stop** types Ctrl+C on
  the task's pty (`TaskControl.interrupt`): always for Flatpak installs and updates, and for the distro's installs
  only until the tool starts changing the system (`pmstatus`, "Running transaction", ":: Processing package
  changes"). Removals, opening and the system upgrade have no Stop.
- **When a task fails** (#735) the message gets **Details**: the last 4 KB of what the script printed
  (`StoreErrors.cleanTail`: colors removed, a progress line only in its last state), in a dialog to select or copy.
  The same text goes to logcat (`PcStore`, warnings) and, through a root script, into the container's
  `/var/tmp/pc-store.log` (the end of earlier failures kept, about 16 KB in all), which `base_logs` hands to Diagnostics,
  so a report's `containers/<name>.txt` carries the real error. A stopped task has no details.
- **The distro's updates** are the daemon's (above, "Updates"): Installed shows the last check's package count
  (`updates`), and asks for a new check when there was none or it is older than a day, and with Check again. Update
  on the packages row, and Update all while packages wait, run `upgrade` (packages and both Flatpak installations),
  after any running check, and follow `updates` every 2 s until the result written after the request arrives; Update
  all with no packages waiting is Flatpak's own update, as before.

- **Catalog**: Flathub's web API (`https://flathub.org/api/v2`, no key; `core/.../flatpak/Flathub.kt` builds the
  URLs and parses the replies, `store/FlathubClient` does the HTTP): the lists `collection/popular`, `trending`,
  `recently-added`, `recently-updated` and `collection/category/<category>` (30 per page, `page`, `per_page`,
  `locale` as `pt_BR`), `POST search` (`{"query","hits_per_page","page"}`), `appstream/<id>` for an app's page
  (name, summary, description markup turned into paragraphs, icon, screenshots, developer, license, homepage,
  version, the verified mark) and `summary/<id>` for the download and installed sizes. Icons and screenshots come
  from `dl.flathub.org` (`store/RemoteImages`, an in-memory cache). Only reverse-DNS ids (`Flathub.isAppId`) reach a
  URL or a command.
- **Container**: the one picked last (`store` shared preferences, the chip's menu with more than one). The store
  first checks for flatpak; without it, "Install it" runs the distribution's package manager as root (the
  distributions of `basepkgs.c`: apt, dnf, pacman with `-Syu`, apk, zypper, xbps), then adds Flathub for the user.
- **Flatpak commands** (`core/.../flatpak/FlatpakScripts.kt`), run by `store/FlatpakRunner`: `start` with the current
  network (as PcWayland's `LaunchActivity`), then `exec` with a pty (`ContainerClient.openShell` with `argv`, as the
  container's user, or as root for the system installation), reading the pty until EIO. `exec` reports no exit
  status, so each script runs as `/bin/sh -c "( <script> ); echo __PCSTORE_EXIT=$?"` and `findExitStatus` reads
  the mark back (PcPrint's drivers do the same):

| What | Script | As |
| --- | --- | --- |
| is flatpak there | `command -v flatpak` (exit 3 when missing) | user |
| install | `flatpak --user remote-add --if-not-exists flathub <repo> && flatpak --user install -y flathub <id>` | user |
| update one, all | `flatpak --user\|--system update -y [<id>]` | user, root for `--system` |
| remove | `flatpak --user\|--system uninstall -y <id> && ... uninstall -y --unused` (the app's data stays) | user, root for `--system` |
| open | `nohup setsid flatpak run <id>` in the background, so it outlives the pty | user |
| installed | `flatpak list --app --columns=application,name,version,branch,installation,origin` in `$( )` (no terminal, so tab-separated rows) | user |
| updates | `flatpak --user\|--system remote-ls --updates --app --columns=application,version`, under `@@user` and `@@system` lines | user |

  Flatpak's install and update progress is read from its own terminal output (`FlatpakProgress`: the last
  "n/m ... p%" line, color codes and carriage returns removed). The window reports its display to PcWayland while
  focused (`TerminalDisplay`), so an app opened from here opens next to it. New apps reach the launcher by
  PcWayland's app watch (`apps` every 5 s while the container runs): nothing to refresh by hand.
- **Update notifications** (`store/UpdateCheck.kt`): the switch on the Installed page (off by default) schedules a
  periodic JobScheduler job, once a day with any network, persisted across reboots; off cancels it. The job runs the
  `updates` script in every **running** container (it never starts one) and posts one notification on the channel
  `store_updates` ("Linux app updates"); tapping it opens the Installed page of that container, updates on top
  (`StoreActivity.EXTRA_TAB`, `EXTRA_CONTAINER`; the `UPDATES` of older notifications opens it too).
- **Ids.** The store owns the job id and notification id 52901 and keeps 52901 to 52909. The distro's package updates
  (below, "Linux updates") use 52910 and up and the channel `linux_updates`, so the person can turn each off on its
  own.

### Linux updates

The daemon's `updates` and `upgrade` (above, "Updates") get their buttons and notifications from the Terminal app
(`updates/LinuxUpdates.kt`):

- **Manage containers** has an Updates part on each container: the state (looking, updating, up to date, what is
  waiting, a check or update that did not finish), the packages and Flatpak apps to update, when it was last checked,
  **Check now** (a running container: `updates` with `check`) and **Update** (`start` with the current network, then
  `upgrade`; a stopped container starts). The page reads `updates` with the usage, every 2 s.
- **Settings** has "Look for Linux updates every day", **off by default**. On, a periodic JobScheduler job (id 52910,
  once a day, any network, persisted) asks every **running** container for a check (it never starts one) and
  schedules a follow job (id 52911, a minute later) that reads `updates` again until each check ended (at most two
  hours of minutes). A container whose new check found something gets the notification "Updates for <container>"
  (channel `linux_updates`, "Linux updates"; id 52910 with the container's name as tag, so one per container) with the
  packages and Flatpak apps it found and an **Update** action (`updates/LinuxUpdateReceiver`, not exported). Tapping
  the notification opens Manage containers (`MainActivity.EXTRA_SHOW_MANAGE`).
- **Update**, from the page or the notification, shows "Updating <container>" on that notification while `updates`
  says `upgrading`, then "<container> is up to date" or that it could not be updated (with Update again). The store's
  ids are 52901 to 52909; these take 52910 and 52911.

### Linux browser

Android apps' web links can open in a browser of a container (#727), so a link tapped in Gmail or Messages lands in
the Linux Chrome or Firefox with its tabs, extensions and sign-ins (`browser/`, `core/.../LinuxBrowser.kt`).

- **Settings**: "Open web links in a Linux browser", **off by default**. On, it enables the activity-alias
  `LinuxBrowser` (`android:enabled="false"` in the manifest, `PackageManager.setComponentEnabledSetting`; off puts
  it back to the manifest's state, so Android drops it from the browsers and from the browser role) and offers
  Android's "set as default browser" question (`RoleManager.createRequestRoleIntent(ROLE_BROWSER)`), or its Default
  apps page (`Settings.ACTION_MANAGE_DEFAULT_APPS_SETTINGS`) when the role is already this app's; the "Choose
  default browser" button does the same later. Then the container (the first one until the person picks) and the
  browser: "System default (xdg-open)" or one of the container's launcher entries that list
  `x-scheme-handler/https` in `MimeType` (`apps` version 2), except the X11 bundle's "Android" entry. Picking
  another container goes back to xdg-open. The choices are kept per Android user (`linux_browser` preferences),
  as is the alias state, so it works in the desktop's user (user 10) like any other setting of the app.
- **The alias** handles `VIEW` of `http` and `https` with `DEFAULT` and `BROWSABLE`, labelled "Linux browser". Its
  `LinuxBrowserActivity` (`Theme.NoDisplay`, not exported itself) has no window: it reads the link and the caller
  (`Activity.getLaunchedFromPackage`), finishes, and hands the link to `LinuxLinks` on a thread.
- **Forwarding**: anything but `http://` or `https://` followed by a link without spaces or control characters (at
  most 16000 characters) is refused. The container starts with the current network and VPN (`start`, as for an app
  opened from the launcher; a toast says so when it was stopped), then `exec` with `track` runs the browser's
  `Exec` (`exec_args`: `%u %U %f %F` take the link, `%c` the name, `%i` the icon, the other codes go away, and an
  `Exec` without a link code gets the link as its last word) or `xdg-open <link>`. The link is always one word of
  `argv`, never a shell line, and starts with its scheme, so it is never read as an option. The environment adds
  the launcher's display variables (PcWayland's `Launch.environment`) and an **empty `BROWSER`**: the default
  `BROWSER` is the bundle's xdg-open, which the distro's xdg-utils falls back to when no Linux app takes the link,
  and it would send the link back to Android. `launch_status`, on a connection of its own (the daemon keeps the launch's
  until the command ends), waits 3 s: a browser still running, or one that
  ended with 0 (it handed the link to its running copy), opened the link.
- **Back to Android**: when the container cannot start, the command fails or ends with an error within those 3 s,
  a toast says so and the link opens in an Android browser: the only other app for it directly, else Android's
  chooser without the Linux browser (`EXTRA_EXCLUDE_COMPONENTS`). A link that the compositor (PcWayland) starts,
  which is a Linux app's link through the bundle's xdg-open, goes the same way at once: sent back to the container
  it would go round forever.

## Protocol

[`containerd/PROTOCOL.md`](containerd/PROTOCOL.md) is the contract: one JSON object per line, `version`, `list`,
`create`, `provision`, `start`, `antigravity`, `stop`, `delete`, `rename`, `exec`, `kill`, `android_shell`, `resize`, `apps`, `icon`, `stats`, `base_logs`, `container_options`, `launch_status`, `updates`, `upgrade`, `watch_apps`, `usb_list`,
`usb_share`, `usb_unshare`, `disk_list`, `disk_share`, `disk_unshare`, progress events, fds by
`SCM_RIGHTS`, error codes. Change it only together with `containerd/src/server.c`, `ContainerClient.kt` and this
README.

## Tests

```sh
make -C containerd test                      # C tests of the daemon on a fake machine + its socket (python)
PCC_TRIAL_ROOTFS=/path/rootfs.tar.xz make -C containerd test   # also real rootless containers (see below)
core/run_tests.sh                            # JUnit tests of core/ with external/kotlinc and JUnit from prebuilts
python3 -m unittest discover -s tests        # UI strings: both languages, placeholders, no em dash, ids exist
tools/typecheck.sh                           # compiles core + Compose UI against a previous build's jars
```

- `containerd/tests/test_*.c` use `check.h`; the privileged calls go through `sys_ops` and the tests use the
  fake machine of `containerd/tests/fakesys.h` (a fake init "runs" by writing its pid into a cgroup folder).
- `containerd/tests/test_daemon.py` runs the binary on a socket in a temporary folder: JSON lines, fds both
  ways (`socket.send_fds`/`recv_fds`), one process per connection.
- **Host trials**: `pc-containerd --socket PATH --root DIR --rootless` runs real containers as a normal user:
  only container id 0 is mapped (to the caller), files keep the caller as owner, a plain folder stands in for
  the cgroup and there is no id-mapped storage. `TrialTest` in `test_daemon.py` uses it (when `PCC_TRIAL_ROOTFS`
  names an image and user namespaces are allowed) to extract an image, start it, open a shell on a pty, run a
  command without a pty and stop it.
- The JVMs stay small (`-Xmx1g`, `-Xmx1536m`) and run under `systemd-run --user --scope -p MemoryMax=2G` when
  available. `tools/typecheck.sh` needs `out/soong/.intermediates` of a previous build (framework, ART module,
  Connectivity module, xz-java and coroutines jars); it builds no APK.
- In Soong the core tests are `PcTerminalCoreTests` (`atest`-able).

## Build integration

- local manifest: `<project path="packages/apps/PcTerminal" name="android_packages_apps_PcTerminal" remote="pc" revision="lineage-24.0" />`
- `device.mk`: `PRODUCT_PACKAGES += PcTerminal pc-containerd` (the app also `required`s pc-containerd)
- `BoardConfig.mk`: `SYSTEM_EXT_PRIVATE_SEPOLICY_DIRS += packages/apps/PcTerminal/containerd/sepolicy/private`
- Modules: `pc-containerd` (`cc_binary`, system_ext, with `pc-containerd.rc`), `PcTerminalCore`
  (`java_library`, host supported), `PcTerminalCoreTests`, and `PcTerminal` (`android_app`, platform certificate,
  privileged, uses `xz-java`).

## SELinux

`pc_containerd` is a permissive domain with the allow rules for what it does on its own files (`/data/linux`, `/data/misc/pc-wayland`, the device nodes) and none yet for the mounts below (the whole device is permissive for now). It labels
the binary, the socket (`pc_containerd_socket`), `/data/linux` (`pc_linux_data_file`) and
`/data/misc/pc-wayland` (`pc_wayland_data_file`), and lets `system_app` connect, list and watch (inotify) the
compositor's sound folder and open its FIFOs (PcWayland's `AudioHub`). An enforcing build needs: mount
permissions for proc, sysfs, tmpfs, devpts, mqueue, cgroup2 and binds below `/data/linux` (AOSP's neverallows
forbid most of them to a coredomain), `pivot_root`, `cap_userns` capabilities, `open_tree`/`mount_setattr` on
`media_rw_data_file`, writes to `/sys/fs/cgroup`, the external volumes (below), and above all a domain of their own for the containers'
programs (a transition on exec from `pc_linux_data_file`, outside `coredomain`), or a vendor-side helper.

An own home (see Own home) adds `search`, `getattr`, `add_name` and `create` on `media_rw_data_file` folders and
`setattr` (`chown`, `chmod`) on the folders the daemon makes below `/data/media/<userId>/linux`; with the device
permissive nothing is denied now.

The external volumes (see External storage) add to the daemon's domain, with the labels as vold's mounts
carry them (check `ls -Z /mnt/media_rw`; file systems without a `genfscon` label show as `unlabeled`):

- `allow pc_containerd mnt_media_rw_file:dir { search getattr };` for `/mnt/media_rw` (`open`, `flock`).
- `allow pc_containerd { vfat sdcardfs fuse unlabeled }:dir { search getattr mounton };` and
  `allow pc_containerd { vfat sdcardfs fuse unlabeled }:filesystem { getattr unmount };` for `open_tree` and
  the lazy detach of the clones, whichever types the volumes have.
- `allow pc_containerd tmpfs:dir { search add_name remove_name write mounton };` for the container's `/media`
  (`move_mount` onto it, the folders and their removal).
- `allow pc_containerd self:cap_userns { sys_admin setgid setuid };` for the id-mapping user namespace and the
  `setns` of the child, and read of `/proc/<init>/mountinfo` and `/proc/<init>/ns/mnt` of the container's
  processes (`allow pc_containerd <the containers' domain>:process ptrace` and `dir`/`file` read of that
  domain's proc entries), which `exec` already needs for the other namespaces.
- With the containers in a domain of their own, `allow <that domain> { vfat sdcardfs fuse unlabeled }:{ dir file } { open read write create unlink rename getattr setattr ... }`
  (the access to the files on the drives), and none of those types may be in the neverallows of `app_neverallows`
  or `coredomain` for it.

The USB devices and drives (see USB devices and drives) add, as `allow` rules in `pc_containerd.te` (none is in an
AOSP neverallow): `search` and `getattr` on the folders of `usb_device`, `block_device` and `vold_device`, `getattr` on
`/dev/bus/usb/*` (`usb_device`), on `/dev/block/sdX` (`block_device`) and on vold's nodes (`vold_device`), which is all
`open_tree` of a node needs; the netlink socket of kernel uevents (`netlink_kobject_uevent_socket`); and the marker
file in `/data/linux` (`pc_linux_data_file`). An enforcing build also needs `mounton` on the container's tmpfs files
and folders, `lock` on `/data/linux`, `watch` on the marker, read of sysfs (`/sys/bus/usb/devices`, `/sys/block`)
and, to read a partition table again, `open` and `ioctl` (`BLKRRPART`) on `block_device` and `vold_device` nodes,
which `domain.te` forbids to every domain but init, kernel and recovery: that watcher needs a domain of its own that is
not a coredomain. The app's side (`MOUNT_UNMOUNT_FILESYSTEMS`) is a privileged permission of the platform-signed
priv-app; `system_app` already has the binder call into vold.

## Kernel

The kernel has what this needs: user, pid, mount, UTS, IPC and cgroup namespaces, cgroup v2 with memory and pids,
overlayfs, FUSE, seccomp, Landlock, `openat2`, `open_tree`/`move_mount`/`mount_setattr`, `TIOCGPTPEER`,
`cgroup.kill`, System V IPC (`CONFIG_SYSVIPC`, turned on in the device's `pc.config` for X11's MIT-SHM and databases)
and `CONFIG_BINFMT_MISC`.

## Limits

- **Devices** (the classes, the USB devices in every container, the cameras, raw ALSA) were written by reading only,
  with no compiler run, by the owner's order before the OTA.
- **Written without a device run yet**: the memory limits and OOM scores (Memory), the snapd pin, the ROCm, uinput
  and TUN switches, the serial ports and HID raw nodes of a shared USB device, and OSC 7, 8 and 52 were checked
  statically only (the daemon compiled with clang -Wall -Wextra -Werror, the app with `tools/typecheck.sh`).
- **Root shells on the host trial only.** As a normal user only container root is mapped, so the person's
  account is exercised on the device only.
- **External storage** is attached by a watcher process of the daemon (see External storage), written against
  the kernel's sources and not yet run on a device: ownership of each file system, the detach on unplug and
  the mount table of the daemon's namespace (whether vold's mounts reach it) are for a device to confirm.
- **Storage without id-mapped mounts** (old kernel, a file system without support) is bound as is: its files
  show as `nobody` and the container user cannot write them. Tools that insist on a home owned by the account fail
  there (gpg's "unsafe ownership", ssh, makepkg on Arch): a container with an own home (see Own home) has the
  same restriction when the id map is refused, but its home is group-writable for `media_rw`.
- **Arch's keyring** is made by the daemon on the first start with `pacman-key --init` and `--populate` (a session
  piece, as root, with its own `HOME` and a private `/etc/pacman.d/gnupg`; see Session). Not run on a device: how
  long `--init` waits for entropy, and a keyring the image left half made (the check is `trustdb.gpg` plus a public
  keyring), are for the VM test.
- **USB devices and drives** are written against the kernel's sources and not run on a device: the id-mapped clone
  of a device node (that tmpfs takes it, that the container's user and root open it), the uevents and the unlink
  detection, `StorageManager.unmount` and `mount` for the volumes of a USB disk, and the drive coming back when a
  container stops are for a device to confirm. `mount` of kernel file systems does not work in a container (FUSE
  drivers do); sharing a device ends at unplug, a new address is a new sharing; a drive comes back to Android when
  the person gives it back or the container stops, within about 3 s while the app's service runs (Android may
  stop it; opening Terminal starts it again).
- **Game controllers and KVM** are written against the kernel's sources and not run on a device: the clone of an
  input node, SDL and Steam finding the controller without udev's database (they read the node and sysfs), a Bluetooth
  or USB controller appearing as `/dev/input/eventN` with the `input` uevent, and that the host has `/dev/kvm`
  (the kernel config and `ueventd.rc` are the device tree's).
- **Window buttons** are written at every start only when missing; a GTK app started before the container's
  first start after this change shows the old layout until restarted.
- **Name servers** are written at start and again by `network` whenever the VPN or the default network changes
  (`NetworkPolicyService`, which Android may stop; unlocking, opening Terminal or a Linux app starts it again).
- **The VPN rules** are written against netd's source and not run on a device: that `network users add` accepts the
  uid range on a VPN network, that the ip rules then route the container's traffic into the tunnel, and that the
  range is given back when the VPN goes away are for a device to confirm.
- **`/dev/snd`** is shared, but its nodes are `0660 system:audio`: the container's uids cannot open them, and
  Android's audio server holds the cards. Sound goes through PipeWire and the compositor's pipe (see Session).
- **The session** is checked only at `start` and `exec`: a piece that stops is started again at the next one.
- **Android's settings** reach running programs only where they look again: GTK and libadwaita (through dconf) and
  glibc's time zone do; `LANG`, `XCURSOR_SIZE` and Qt's theme are read at a program's start.
- **Sound from Steam games** (reported once: a game installed through Steam played nothing) is not reproduced yet.
  To check on the device, in the container: `pactl info` (default sink `android`), `PULSE_LOG=4 <game>` or the
  game's log; for 32-bit games, the distro's 32-bit `libpulse` and ALSA plugin (Debian: `libpulse0:i386`,
  `libasound2-plugins:i386`; Arch: `lib32-libpulse`, `lib32-pipewire`; Fedora: `pipewire-alsa.i686`,
  `pulseaudio-libs.i686`): without them a 32-bit game falls back to ALSA's hardware devices, which the container
  cannot open (`/dev/snd`, above). Steam's runtime (pressure-vessel) shares `PULSE_SERVER`'s socket with the game.
- **Container uids of 10000 and up** count, for netd's eBPF, as the app id of the same number (rare: distros
  use them for little more than `nobody` 65534).
- **xattrs and file capabilities** in images are not restored (e.g. `ping`'s `cap_net_raw`); device nodes in
  images are skipped (the container gets its `/dev` from the host).
- **The image** is checked against `SHA256SUMS` from the same server; its GPG signature is not checked.
- **Input method**: the on-screen keyboard works (`ui/SoftKeyboard.kt`: typed text, keys and deletions, a composed
  word typed when the keyboard finishes it), but the composition is not drawn in the terminal while it is under way.
  No reflow on resize.
- **Selection** follows the main screen's scrolling; on the alternate screen, or when a program scrolls only
  part of the screen, it stays on the cells, not the text. Mouse reports use X10 or SGR (1006); UTF-8 (1005)
  and urxvt (1015) coordinates are not sent, so X10 stops at column and row 223.
- `/data/linux` is encrypted with the system's device key, not the user's credential key.
- The daemon tracks only launches that ask for it (`track`, see Launches): other commands give no exit status, and
  there is no list of sessions.
- **Written without a device run yet**: launches, updates, the keyring and printing pieces, the microphone option and
  systemd as the init were checked by reading only (no compiler run, by the owner's order before the OTA).

## Antigravity

Google Antigravity (`com.google.android.apps.antigravity`) expects the Android Virtualization Framework Linux
Terminal contract (`com.android.virtualization.terminal.provider`, `SHARE_DIRECTORY`, `android-terminal://start`,
and loopback SSH as user `droid` with Android storage at `/mnt/shared`). PcTerminal implements this contract
directly in a single APK backed by the container chosen in Settings -> **Google Antigravity**:

- **Terminal bridge (`PcTerminal`, `org.lineageos.pcterminal`):** Declares
  `com.android.virtualization.terminal.permission.MANAGE_TERMINAL` (`protectionLevel="normal"`), serves
  `com.android.virtualization.terminal.provider` (`getVmStatus`, `setAutoPortForwardEnabled`, `startVm`,
  `prepareDirectoryShare`), and handles `com.android.virtualization.terminal.action.SHARE_DIRECTORY` and
  `android-terminal://start` in `AntigravityActivity`. All public provider calls and activity launches verify
  that the caller is `com.google.android.apps.antigravity` signed with Google's certificate
  (`hasSigningCertificate` with `CERT_INPUT_SHA256`).
- **Read-only status and setup handoff:** `getVmStatus` queries `features` and `list` without starting the
  container. When Antigravity launches `android-terminal://start` with `setup_terminal.sh` in `ClipData`,
  `AntigravityActivity` parses `SSH_PUB_KEY` and optional `SSH_PORT` (default `2222`, valid range `1024..65535`)
  and calls `startVm`, which sends the `antigravity` daemon command and relies on `pc-containerd`'s shared host
  network namespace so loopback ports need no forwarding proxy. The parser accepts the usual shell forms
  (`export`, `readonly`, `declare -r`, `local`, `${SSH_PORT:-2222}`, a trailing `;`, `&&` or comment), takes the
  first valid assignment, and falls back to the first OpenSSH public key written anywhere in the script.
- **No container chosen yet:** when the daemon answers `not_found` (Settings -> **Google Antigravity** is Off, or
  the chosen container was deleted), `AntigravityActivity` no longer cancels at once. It asks the person to choose
  one of their containers for Antigravity, or opens the Terminal's Install page to add a distribution (Debian or
  Ubuntu work well); the choice reappears when the person comes back to Antigravity's window. Picking a container
  turns the Settings switch on for it and the same `start` or `SHARE_DIRECTORY` request carries on. Closing the
  choice answers `RESULT_CANCELED`; a container that fails to start shows a short message and answers the same.
- **Logs:** every answer other than `RESULT_OK` is logged under the `PcTerminalAntigravity` tag with its reason
  (caller check, unknown request, missing or unreadable script, script without a usable key or port with only its
  size and variable names, daemon error code, the person backing out), so `adb logcat -s PcTerminalAntigravity`
  shows why Antigravity reported "canceled".
- **Container bridge:** For the chosen container (`features.antigravity`), `pc-containerd` stores the active key
  and port in `antigravity.json`, mounts Android's storage at `/mnt/shared`, adds the `droid` alias (uid/gid 1000,
  passwordless sudo, `/home/droid` linked to the user's home), ensures `openssh-server` (`openssh` on Arch/Void)
  is installed on demand in that chosen container only, and runs `sshd` on `127.0.0.1:<port>` with
  public-key-only authentication.
- **Platform note:** Callers that query or target the AVF terminal interface via
  `.setPackage("com.android.virtualization.terminal")` require platform support (package/authority resolution)
  when `PcTerminal` keeps its `org.lineageos.pcterminal` package name.
- **Storage access:** `com.google.android.apps.antigravity` requires All files access
  (`MANAGE_EXTERNAL_STORAGE`) to deploy `.language_server_shim` and workspace configuration into the selected
  directory's `.gemini` folder.

## License

Apache License 2.0, see [LICENSE](LICENSE). Copyright 2026 Mateus Seiboth. Third-party code keeps its own
license (see Credits).

## Credits

This app is part of LineageOS for PCs and builds on:

- [LineageOS](https://lineageos.org) ([GitHub](https://github.com/LineageOS)): the platform and build tree.
- [The Android Open Source Project](https://source.android.com): the framework, bionic, the Kotlin compiler, the
  Jetpack Compose and AndroidX prebuilts, and [XZ for Java](https://tukaani.org/xz/java.html) (`external/xz-java`).
- [Linux Containers image server](https://images.linuxcontainers.org) ([GitHub](https://github.com/lxc/lxc-ci)):
  the distribution images and their index.
- [distrobox](https://distrobox.it) ([GitHub](https://github.com/89luca89/distrobox)): the idea and the sharing
  model (home, devices, host network); no code was taken from it.
- [LXC](https://linuxcontainers.org/lxc/) and [runc](https://github.com/opencontainers/runc): the container
  techniques used as references (mounting through `/proc/self/fd`, `pivot_root(".", ".")`); no code was taken.
- [xterm](https://invisible-island.net/xterm/) and [VT100.net](https://vt100.net): the control sequences and the
  DEC parser model the terminal follows; the emulator is our own code.
- [PipeWire](https://pipewire.org) and [WirePlumber](https://pipewire.pages.freedesktop.org/wireplumber/)
  ([GitLab](https://gitlab.freedesktop.org/pipewire)), [D-Bus](https://www.freedesktop.org/wiki/Software/dbus/),
  [dbus-broker](https://github.com/bus1/dbus-broker), [systemd](https://systemd.io)'s `systemd-socket-activate` and
  [xwayland-satellite](https://github.com/Supreeeme/xwayland-satellite): the session the daemon starts inside a
  container runs the distribution's own copies of them. The PipeWire fragment uses only the documented options of
  `libpipewire-module-pipe-tunnel` and `context.exec`; no code or configuration was taken from these projects.
- [Orca](https://orca.gnome.org) ([GitLab](https://gitlab.gnome.org/GNOME/orca)),
  [eSpeak NG](https://github.com/espeak-ng/espeak-ng), [Speech Dispatcher](https://freebsoft.org/speechd)
  ([GitHub](https://github.com/brailcom/speechd)) and [AT-SPI](https://gitlab.gnome.org/GNOME/at-spi2-core): the
  screen reader the daemon installs and starts in a container is the distribution's own build of them; no code was
  taken.
- [glibc](https://www.gnu.org/software/libc/) ([sourceware](https://sourceware.org/git/?p=glibc.git)): the layout of
  `locale-archive`'s header (`locale/locarchive.h`), read to see which locales a container has, and `localedef`, run
  from the distribution. [fontconfig](https://www.freedesktop.org/wiki/Software/fontconfig/) reads the `conf.d` file
  the daemon writes. [libadwaita](https://gitlab.gnome.org/GNOME/libadwaita): the names and colors of GNOME's accent
  colors, matched by hue. Android's tzdata format comes from bionic (`libc/tzcode/bionic.cpp`). No code was taken.
