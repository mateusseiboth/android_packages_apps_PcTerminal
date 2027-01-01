# pc-containerd protocol (version 1)

`pc-containerd` is the root service that keeps the Linux containers of LineageOS for PCs. Clients (the
PcTerminal app, the Wayland compositor) talk to it over a Unix stream socket. This file is the contract:
the daemon (`src/server.c`) and every client follow it exactly.

## Transport

- Socket: `/dev/socket/pc-containerd` (`SOCK_STREAM`, created by init from `pc-containerd.rc`). In Java,
  `LocalSocketAddress("pc-containerd", LocalSocketAddress.Namespace.RESERVED)`.
- Who may connect: root and the system app (`android.uid.system`) of any user, that is a peer uid with
  `uid == 0` or `uid % 100000 == 1000` (`SO_PEERCRED`). Other peers are disconnected without a reply.
- One JSON object per line, UTF-8, ended by `\n`. A line is at most 65536 bytes; a longer line is answered
  with `bad_request` and dropped.
- Requests on one connection are answered in order, one at a time. A client that wants to do something
  while a long request (`create`) runs opens another connection. A connection may stay open and idle.
- **The Android user is never sent.** Every request acts on the containers of the Android user of the
  peer: `userId = peer uid / 100000`. Root (uid 0) is user 0. A `user_id` (or any other user field) in
  the JSON is ignored. A client that serves one user (the compositor of user 10) connects as that user's
  system uid, `userId * 100000 + 1000` (1001000 for user 10); there is no exception for root.

## File descriptors

File descriptors travel as `SCM_RIGHTS` ancillary data on the `sendmsg` that carries the line.

- Client to daemon (`create`, `resize`): attach exactly one fd to the bytes of the request line. In Java,
  `LocalSocket.setFileDescriptorsForSend(arrayOf(fd))` and then write the whole line in one `write`.
- Daemon to client (`exec` with `pty`, `icon`): the fd is attached to the reply line, and the reply has
  `"fd":true`. In Java, read the line, then `LocalSocket.getAncillaryFileDescriptors()`. A reply without
  `"fd":true` carries no fd.

## Messages

Request: `{"id":N,"cmd":"<command>", ...arguments}`. `id` is any integer the client picks; replies and
events repeat it. Unknown arguments are ignored.

Success: `{"id":N,"ok":true, ...results}`

Failure: `{"id":N,"ok":false,"error":"<code>","message":"<English detail for logs>"}`. Clients show their
own text for the `error` code; `message` is for logs only.

Event (zero or more, before the final reply of the same id): `{"id":N,"event":"progress", ...}`. Two requests send
their events after the reply, on a connection that stays theirs: `exec` with `track` (`exit`) and `watch_apps`
(`apps_changed`).

A request that is not valid JSON, has no integer `id` or no string `cmd` is answered with `"id":0` and
`bad_request`.

## Names

- Container `name`: `[a-z0-9][a-z0-9-]{0,30}` (also the container's host name and the cgroup name).
- Container `user`: the account the person uses inside, `[a-z_][a-z0-9_-]{0,31}`, default `user`. It
  always has uid and gid 1000 inside the container.
- A container `state` is `"running"` or `"stopped"`.

## Commands

### `version`

`{"id":1,"cmd":"version"}` -> `{"id":1,"ok":true,"protocol":1}`

### `list`

`{"id":1,"cmd":"list"}` ->

```json
{"id":1,"ok":true,"containers":[
  {"name":"debian","distro":"debian","release":"trixie","created":1764072000,"user":"mateus","state":"running"}
]}
```

`created` is Unix time in seconds. Sorted by name.

### `create`

Extracts a rootfs into a new container. The client downloads and decompresses the image itself and
passes an fd (a pipe or a file) that reads as a **plain, uncompressed tar** stream (the `rootfs.tar.xz` of
images.linuxcontainers.org after xz decoding).

`{"id":2,"cmd":"create","name":"debian","distro":"debian","release":"trixie","user":"mateus","own_home":false}` + one fd

`own_home` (optional, default `false`) gives the container a home of its own: `/home/<user>` is the folder
`linux/<name>/home` of the person's storage and Android's storage is mounted at `/mnt/android` (README, "Own home").
Without it `/home/<user>` is Android's storage. The choice is kept in the container's `config.json`, shown as
`"own_home"` in `list` and in every container reply, and cannot be changed afterwards.

Events while reading: `{"id":2,"event":"progress","bytes":104857600,"files":2048}` (bytes of tar read so
far, entries extracted), at most about every 250 ms.

Reply: `{"id":2,"ok":true,"container":{...same fields as in list...}}`. The container is stopped. A distribution
that has a package table (`containerd/src/basepkgs.c`) is left with `/var/lib/pc-containerd/base-packages.todo`, so
`provision` (below) installs sound and graphics next, and every start retries it until it works.

On failure nothing is left behind. Errors: `bad_name`, `bad_user`, `exists`, `no_fd`, `bad_archive`,
`no_space`, `io`.

### `start`

`{"id":3,"cmd":"start","name":"debian","dns":["192.168.1.1","1.1.1.1"]}` -> `{"id":3,"ok":true,"state":"running"}`

Starts the container's init, then the session of the container's user: a D-Bus session bus, PipeWire with
`pipewire-pulse`, and `xwayland-satellite` on `:0`, each only when its programs are in the container (README,
"Session"; also PcWayland's `pc-camera`, Android's cameras as PipeWire camera nodes, and `pc-audio`, Android's sound
devices as PipeWire sinks and sources, when pc-portal has not started it), and applies the stored Android settings (see
`settings`). Apps that open `/dev/video*` themselves do not get Android's cameras through `pc-camera`; the `camera`
class of `container_devices` gives them the UVC nodes directly while Android does not use them. A missing piece never fails the request. `dns` (optional, at most 3 IPv4 or IPv6 addresses) is written to the
container's `/etc/resolv.conf`, also when the container already runs (the network may have changed); without it the
file is left as it is. `vpn_net_id` and `vpn_dns` (optional) name the active VPN: its netd network id (0 for none, at most 65535)
and its name servers; with them the VPN policy is applied first (see `network`) and, when the containers follow the VPN now, `vpn_dns`
takes the place of `dns` in the file. Without `vpn_net_id` the policy stays as it was. Starting a running container succeeds and only starts the session pieces that are not running. Errors: `not_found`, `start_failed`, `bad_request`.

### `provision`

`{"id":4,"cmd":"provision","name":"debian","dns":["192.168.1.1"]}` -> `{"id":4,"ok":true,"state":"running"}`

Installs the sound and graphics packages of the container's distribution (README, "Sound and graphics"): PipeWire with
its PulseAudio server, and Mesa's OpenGL, Vulkan and VA-API drivers. Starts the container when it is stopped (`dns`,
`vpn_net_id` and `vpn_dns` as in `start`), runs the package manager as the container's root, and answers when it ends,
which takes minutes: the connection stays quiet meanwhile and at most half an hour. On success the pending file is gone,
the session starts (so PipeWire runs) and the reply is as `start`'s. It also works, and runs again, on a container
that is not pending. A distribution without a table answers ok and changes nothing. Errors: `not_found`,
`start_failed`, `bad_request`, and when the packages could not be installed (the log is
`/var/log/pc-base-packages.log` in the container, see `base_logs`): `provision_offline` (the package lists or the
packages could not be downloaded), `provision_keys` (a signature could not be checked: the container's keyring is out
of date), `provision_refused` (the package manager refused the sound packages), and `provision_failed` for anything
else (the script could not run, or failed without saying why).

### `base_logs`

`{"id":5,"cmd":"base_logs"}` -> `{"id":5,"ok":true,"logs":[{"name":"arch","distro":"archlinux","log":"+ pacman -Sy ...\n"}]}`

The end of every container's sound and graphics log (`/var/log/pc-base-packages.log`, see `provision`), for bug
reports (PcDiagnostics puts them in its log zip): at most its last 16 KiB, from the first whole line. After it, under a
`--- /var/tmp/pc-portal.log ---` line, the last 8 KiB of the session's portal log (PcWayland's pc-portal and the
screen casts it starts write there; the session's pieces otherwise have their output on `/dev/null`), then under a
`--- /var/tmp/pc-camera.log ---` line the last 8 KiB of the camera bridge's log (PcWayland's pc-camera, see `start`),
then under a `--- /var/tmp/pc-store.log ---` line the last 8 KiB of the app store's failed tasks (what each printed),
then under a `--- /var/tmp/pc-systemd.log ---` line the last 8 KiB of what systemd printed on its console in a container
started with systemd (see `container_options`).
Only the caller's Android user's containers, running or not; a container with none of these files (or where they are
not regular files) is left out. A daemon older than this answers `bad_request`.

### `network`

`{"id":31,"cmd":"network","dns":["192.168.1.1"],"vpn_net_id":104,"vpn_dns":["100.100.100.100"]}` -> `{"id":31,"ok":true,"vpn_net_id":104}`

The network changed (README, "Network and VPN"). The members are those of `start`. The containers' uid range
(`2000000000 + userId * 100000`, 65536 ids) is given to the VPN's network with netd (`ndc network users add`) when
the `vpn` switch (see `features`) says `follow`, and taken from the one it held before; `bypass`, or `vpn_net_id` 0,
leaves them on the physical network. Every running container's `/etc/resolv.conf` is rewritten with `vpn_dns` when
they follow the VPN, else with `dns`. The reply says which network the containers follow now (0 none): netd
refusing the range leaves them on the physical network and answers 0. The network id and what was applied are kept
in `/data/linux/<userId>/network.json` with the boot id, because netd forgets the rules at a reboot. Errors:
`bad_request`.

### `stop`

`{"id":4,"cmd":"stop","name":"debian"}` -> `{"id":4,"ok":true,"state":"stopped"}`

Sends SIGTERM to every process of the container, waits up to 5 s, then kills what is left. Stopping a
stopped container succeeds. Errors: `not_found`.

### `delete`

`{"id":5,"cmd":"delete","name":"debian"}` -> `{"id":5,"ok":true}`

Stops the container if needed and removes it with its files. The `linux/<name>/home` folder of a container with an own
home stays in the person's storage. Errors: `not_found`, `io`.

### `rename`

`{"id":6,"cmd":"rename","name":"debian","new_name":"work"}` -> `{"id":6,"ok":true,"container":{...}}`

Only a stopped container. Errors: `not_found`, `bad_name`, `exists`, `running`.

### `exec`

Runs a command inside the container. Starts the container first when it is stopped, and the session pieces
that are not running (see `start`) before the command.

```json
{"id":7,"cmd":"exec","name":"debian","argv":["gedit","/home/mateus/a.txt"],
 "env":{"GDK_BACKEND":"wayland"},"cwd":"/home/mateus","user":"mateus","pty":false}
```

- `argv` (optional): the command. A name without `/` is looked up in the container's `PATH`. Default: the
  user's login shell from the container's `/etc/passwd` (falls back to `/bin/sh`) as a login shell
  (`["/bin/bash","-l"]`).
- `user` (optional): `"root"` or the container's `user`; default the container's `user`.
- `cwd` (optional): default the user's home (`/home/<user>`, `/root` for root).
- `env` (optional): string values added over the defaults below.
- `track` (optional, default `false`, only without `pty`): a launch the daemon follows (README, "Launches"). The reply
  adds `launch`, the id for `launch_status`, and when the command ends within 120 s an event follows on the same
  connection: `{"id":N,"event":"exit","pid":42,"status":1,"signal":0,"elapsed_ms":800,"stderr":"..."}` (`pid` as in
  the reply, `status` -1 when a signal ended it, `stderr` its last 4 KiB). Use a connection of its own for it.
- `pty` (optional, default `false`): when `true`, the daemon creates a pseudo terminal inside the
  container, the command gets it as its controlling terminal on stdin/stdout/stderr, and the **master fd
  is attached to the reply**. `rows`/`cols` (optional, default 24x80) set its size. When `false`, stdin,
  stdout and stderr are `/dev/null` and nothing is attached.

Default environment: `PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:/usr/games:/usr/local/games:/run/pc-x11/bin`
(`DEFAULT_PATH` of `src/runtime.h`, the games folders included since Debian and Ubuntu put games there; a `PATH`
set in the container's `/etc/environment` replaces everything before the X11 bundle, which stays last), `HOME`, `USER`,
`LOGNAME`, `SHELL`, `LANG` (`<locale>.UTF-8` of the stored settings when the container has that locale, else
`C.UTF-8`), `TERM=xterm-256color` (with `pty`), `XDG_RUNTIME_DIR=/run/user/<uid>`,
`WAYLAND_DISPLAY=/run/pc-wayland/wayland-0`, `XDG_SESSION_TYPE=wayland`, `QT_QPA_PLATFORM=wayland;xcb`,
`DISPLAY=:0`, `DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/<uid>/bus`,
`PULSE_SERVER=unix:/run/user/<uid>/pulse/native`, `container=pc-containerd`, `FLATPAK_USER_DIR=/var/lib/flatpak-user` (the user only: root keeps its own),
`BROWSER=/run/pc-x11/bin/xdg-open` (links and files to Android, see the README's Session),
`PC_STORAGE=/home/<user>` (where Android's files are: `/mnt/android` in a container with an own home, see the README's Own home),
`XDG_CURRENT_DESKTOP=CapivaOS`,
`XDG_DATA_DIRS=/usr/local/share:/usr/share:/var/lib/flatpak-user/exports/share:/var/lib/flatpak/exports/share:/run/pc-x11/share`,
`XDG_DESKTOP_PORTAL_DIR=/run/pc-x11/share/xdg-desktop-portal/portals` (the bundle's portal backends, see the README's Session),
`XCURSOR_SIZE` (the stored `cursor_size`, else 24), `QT_QPA_PLATFORMTHEME=gtk3`. `TZ` is not set: the time zone is
`/etc/localtime` (see `settings`). `<uid>` is 1000 for the container's user and 0 for root.

Reply: `{"id":7,"ok":true,"pid":42}` (`pid` inside the container's pid namespace), plus `"fd":true` and
the pty master with `pty`. The process is not tied to the connection: closing the socket does not stop
it. Closing the pty master hangs up the terminal (SIGHUP to its session).

Errors: `not_found`, `start_failed`, `bad_user`, `exec_failed` (the command could not be run; `message`
says why, e.g. `No such file or directory`).

### `kill`

`{"id":8,"cmd":"kill","pid":1234}` -> `{"id":8,"ok":true}`

Ends the app of a Linux window that does not answer a close. `pid` is the process's pid on the host (what the
Wayland socket's `SO_PEERCRED` gives). It must be a process of the caller's containers (its cgroup is
`pc-containers/u<user>-<name>`). The caller's user is the peer's uid / 100000 (`SO_PEERCRED`), never a field of the request. The daemon opens a
pidfd first, reads the cgroup and name, checks the process is still alive, then signals only through the pidfd (so a
reused pid is never hit): SIGTERM, up to 2 s, then SIGKILL, and replies when the process is gone or killed. When the process is the X11 bridge (`xwayland-satellite` or `Xwayland`, which serve every
X11 window of the container) nothing is sent and the reply is `{"id":8,"ok":true,"x11":true}`: the caller finds the
X11 app itself and ends it with `exec`.

Errors: `bad_request` (no pid), `not_found` (not a process of the caller's containers).

### `settings`

Android's settings the caller's containers follow (README, "Android's settings"). The compositor sends them at login
and whenever one changes. Every member is optional: a missing one keeps the stored value.

`{"id":18,"cmd":"settings","locale":"pt_BR","time_zone":"America/Cuiaba","dark":true,"accent":"#6750a4","cursor_size":24}`
-> `{"id":18,"ok":true,"applied":1}`

- `locale`: language and territory as glibc names them, `[a-z]{2,3}` then optionally `_` and two capital letters or
  three digits (`pt_BR`, `en`, `es_419`).
- `time_zone`: an Olson id (`America/Cuiaba`); letters, digits, `/_+-`, no `..`.
- `dark`: dark mode. `accent`: `#rrggbb`, Android's accent color (Monet's `system_accent1_500`); the daemon uses the
  nearest GNOME accent color (blue, teal, green, yellow, orange, red, pink, purple, or slate for a gray).
- `cursor_size`: 8 to 256, the pointer's size in pixels at scale 1 (24 for Android's default pointer).
- `text_scale`: 50 to 300, Android's font size in percent (`Configuration.fontScale` 1.15 is 115).
- `clock_24h`: Android's 24-hour clock. `animations`: false when Android removes animations (Remove animations, or
  an animator duration scale of 0).

The daemon keeps them in `/data/linux/<userId>/settings.json` (root's, 0600) and, for each running container (their
number is `applied`) and at every later start: writes `/etc/localtime` (a link to the distro's
`/usr/share/zoneinfo/<zone>`, or the zone's TZif data from Android's tzdata when the distro has none) and Debian's
`/etc/timezone` when it exists; makes the locale with `localedef` (as root) when glibc lacks it and has its sources;
and runs, as the container's user, a script that sets `org.gnome.desktop.interface` `color-scheme`, `accent-color`,
`cursor-size` and, when it is Adwaita, `gtk-theme` (Adwaita-dark in dark mode) with `gsettings`, once the session bus
is up. `LANG` and `XCURSOR_SIZE` of later `exec` requests follow (see `exec`). Errors: `bad_request` (a value that is
not valid; nothing is stored), `io`.

### `features`

`{"id":30,"cmd":"features","gamepads":true,"kvm":true,"vpn":"follow","screen_reader":false,"kfd":false,"uinput":false,"tun":false,"antigravity":"debian"}` ->
`{"id":30,"ok":true,"gamepads":true,"kvm":true,"screen_reader":false,"kfd":false,"uinput":false,"tun":false,"vpn":"follow","antigravity":"debian","kvm_available":true,"kfd_available":false,"gamepad_nodes":2}`

The switches of the caller's containers (README, "Gamepads, KVM and the VPN"): all on by default but `screen_reader` and `antigravity`.
The device switches go together with each container's classes (`container_devices`): a node is given when both are on. Every member of
the request is optional: without any, the reply only reads them. `gamepads` shows the host's game controllers
(`/dev/input/eventN` and `/dev/input/jsN` of the input devices that have a joystick or gamepad button) in every
running container, and `kvm` shows `/dev/kvm`, each as an id-mapped clone owned by the container's user. They are
kept in `/data/linux/<userId>/features.json` (root's, 0600); the request applies them to the running containers
at once, `start` and the watcher do it for the others, and a controller that is unplugged or plugged in follows
within a moment. `vpn` is `follow` or `bypass` (see `network`). `screen_reader` (off by default, unlike the others) starts Orca with
each container's session, from the next start or exec of the container on (PcWayland's `a11y` bridge service gives
it its keys). `kvm_available` is whether the host has
`/dev/kvm`; `gamepad_nodes` how many controller nodes it has now. `kfd` shows `/dev/kfd` (ROCm on AMD GPUs;
`kfd_available` says whether the host has it), `uinput` `/dev/uinput` (virtual input devices, which Android gets too) and
`tun` `/dev/net/tun` (Android's `/dev/tun`; it only works in a network namespace the container makes itself, as podman's
pasta does), the same way as `kvm`.
`antigravity` (off by default, `null` when off) names the container that serves the
Google Antigravity app (README, "Antigravity"): `null` or `""` turns it off, a valid container name turns it on for that
container (stopping the previous container's Antigravity SSH server and starting the new one's loopback SSH server when
running). Deleting that container clears `antigravity`; renaming it follows the new name. Errors: `bad_request`, `io`.

### `container_options`

`{"id":40,"cmd":"container_options","name":"debian","microphone":"allow","systemd":true}` -> `{"id":40,"ok":true,"container":{...}}`

The person's choices for one container, kept in its `config.json`; both members are optional (without them the reply
only reads them). `microphone` is `allow` (the default), `ask` or `deny`: whether PcWayland gives the container's
`android-mic` source Android's microphone (README, "Microphone"). `systemd` makes systemd the container's init from
its next start (README, "systemd"); the session then also starts the user's manager (`systemd --user`), and its bus
is the session bus when the distro has the user's `dbus.socket`. `list` and every reply with a container carry both. Errors: `not_found`,
`bad_request`, `io`.

### `launch_status`

`{"id":41,"cmd":"launch_status","launch":"L1767000000-812-0","wait_ms":3000}` ->
`{"id":41,"ok":true,"state":"exited","status":127,"signal":0,"elapsed_ms":40,"stderr":"foo: error while loading shared libraries..."}`

A launch `exec` followed (`"track":true`): `state` is `running` until the command ends, then `exited` with its exit
`status` (-1 when a signal ended it), `signal`, `elapsed_ms` and the last 4 KiB of its `stderr` (UTF-8, cut bytes
replaced by `?`). `wait_ms` (optional, at most 10000) waits that long for the end. Records are kept an hour. Errors:
`not_found`, `bad_request`.

### `updates`

`{"id":42,"cmd":"updates","name":"debian","check":true}` ->
`{"id":42,"ok":true,"state":"checking","packages":12,"system_flatpaks":0,"flatpaks":3,"checked":1767000000,"failed":false}`

The last update check of the container (README, "Updates"); with `check` a new check starts in the background when
the container runs (it never starts one). `state`: `stopped`, `idle`, `checking` or `upgrading`. The counts are null
until a check wrote them, and `packages` is -1 when the distro cannot tell (Arch without pacman-contrib). Ask again for
the result. Errors: `not_found`.

### `upgrade`

`{"id":43,"cmd":"upgrade","name":"debian"}` -> `{"id":43,"ok":true,"state":"upgrading"}`

Upgrades the distro's packages and both Flatpak installations in the background, starting a stopped container;
`updates` shows `upgrading` until it ends, then the new counts and `failed`. Errors: `not_found`, `start_failed`,
`unsupported` (no package manager the daemon knows).

### `watch_apps`

`{"id":45,"cmd":"watch_apps"}` -> `{"id":45,"ok":true,"containers":["debian","fedora"]}`, then on the same connection,
for as long as it stays open:

```json
{"id":45,"event":"apps_changed","name":"debian","reason":"files"}
```

Tells the client when to read `apps` again (README, "App changes"), in place of polling. The reply lists the caller's
running containers, which are watched from now on, in no particular order. Each event names one container of the
caller's Android user and says why:

- `files`: a `.desktop` file in one of the `applications/` folders `apps` reads was created (a link, as Flatpak exports
  them), renamed into place, written or removed, or such a folder appeared or went away. The folders are those of
  `apps`: `XDG_DATA_HOME` (default `~/.local/share`), `XDG_DATA_DIRS` (default `/usr/local/share:/usr/share`), then
  `/var/lib/flatpak/exports/share` and `/var/lib/flatpak-user/exports/share`, each with `/applications`. The changes of
  one container within 500 ms make one event.
- `started`: the container started after the request and is watched from then on; read its apps.
- `stopped`: the container stopped or was deleted and is no longer watched (`apps` still reads a stopped container).

Starts and stops are seen within a second. Containers without an own home share the home folder, so a change there
gives each of them an event. Any line the client sends, or hanging up, ends the watch; nothing more is sent. Give it a
connection of its own: the daemon answers nothing else on it. The client keeps its own copy of the lists: it reads
`apps` of every container once after the reply, then again for the container of each event. A daemon older than this
answers `bad_request` (unknown command): keep polling then. Errors: `bad_request` (the connection is not a socket
client of its own, which only happens in the host tests), `io` (no inotify).

### `container_devices`

`{"id":44,"cmd":"container_devices","name":"debian","camera":false,"alsa":true}` -> `{"id":44,"ok":true,"container":{...}}`

The classes of host devices one container gets (README, "Devices"): `gpu`, `kfd`, `kvm`, `usb`, `serial`, `hidraw`,
`input`, `uinput`, `tun`, `camera` and `alsa`, each true or false and optional (without any, the reply only reads
them). All are on by default but `alsa`. They are kept in the container's `config.json` under `devices`, and `list`
and every reply with a container carry `"devices":{"gpu":true,...}`. A running container gets or loses the nodes at
once; `gpu` changes at the next start. Errors: `not_found`, `bad_request`, `io`.

### `antigravity`

`{"id":34,"cmd":"antigravity","ssh_key":"ssh-ed25519 AAAA...","ssh_port":2222,"dns":["192.168.1.1"]}` ->
`{"id":34,"ok":true,"name":"debian","state":"running"}`

Starts the container selected by `features.antigravity` (if stopped) and ensures its loopback SSH bridge (`sshd` or
`dropbear` on `127.0.0.1`, installing OpenSSH on demand when absent and the distribution has a package table in
`basepkgs.c`) is running with the `droid` alias and `/mnt/shared` storage. `ssh_key` (optional) is a single-line OpenSSH
public key (`ssh-`, `ecdsa-`, or `sk-`); `ssh_port` (optional, default `2222`, range `1024` to `65535`) is the loopback
port. Both are saved in `/data/linux/<userId>/antigravity.json` (root's, `0600`) and written into the container's
`/var/lib/pc-containerd/antigravity/{sshd_config,authorized_keys}`; changing `ssh_port` while the container is running
restarts the Antigravity SSH server on the new port. `dns`, `vpn_net_id` and `vpn_dns` (optional) work as in `start`.
Errors: `not_found` (no Antigravity container configured or missing), `bad_request`, `start_failed`, `io`.

### `export`

`{"id":32,"cmd":"export","name":"debian"}` with a writable fd -> `progress` events, then `{"id":32,"ok":true,"bytes":123456,"files":41000}`

Writes the stopped container as a tar compressed with zstd into the fd (README, "Backup and restore"): the rootfs
with the container's own ids, its first entry `.pc-backup.json` with the container's `name`, `distro`, `release`,
`user` and `created`. Events: `{"id":32,"event":"progress","bytes":...,"files":...}`, as `create`. `bytes` in the reply
is the compressed size. Errors: `not_found`, `running`, `no_fd`, `io`, `cancelled`.

### `import`

`{"id":33,"cmd":"import","name":"debian-copy"}` with a readable fd -> `progress` events, then `{"id":33,"ok":true,"container":{...}}`

Makes a container from an archive `export` wrote: the fd reads as that zstd stream. `name` (optional) replaces the
archive's. Events and reply as `create`. On failure nothing is left behind. Errors: `bad_name`, `exists`, `no_fd`,
`bad_archive` (not zstd, not a tar, or without `.pc-backup.json`), `no_space`, `io`, `cancelled`.

### Cancelling

`export` and `import` run long. While one runs, the client cancels it by sending any line on the same connection
(the app sends `{"id":0,"cmd":"cancel"}`) or by closing it: the daemon polls the connection between entries and
chunks and ends the request with the error `cancelled`.

### `android_shell`

A shell on Android itself, outside every container, as `adb shell` gives it: `/system/bin/sh` as the
`shell` user (2000) with adbd's supplementary groups, in SELinux's `shell` domain, so `su` takes it to root on
a userdebug build. Nothing runs as root directly.

`{"id":9,"cmd":"android_shell","rows":40,"cols":120}` -> `{"id":9,"ok":true,"pid":4321,"fd":true}` + the pty
master fd

- `rows`/`cols` (optional, default 24x80): the terminal's size.
- The pty comes from the host's devpts; `pid` is the host pid. The environment is the daemon's (init's
  `PATH`, `BOOTCLASSPATH` and the rest, which `am`, `pm` and `cmd` need) plus `HOME=/data/local/tmp`,
  `TERM=xterm-256color` and `USER=shell`; the shell starts in `/data/local/tmp`.
- For a user other than 0 the shell runs in a mount namespace of its own (a slave of init's) with
  `/mnt/user/<user>` bound on `/storage`, as the zygote does for that user's apps, and has that user's everybody
  group (`<user>09997`), so `/sdcard` and `/storage/emulated/<user>` are that user's storage (issue #744).
- The peer check is the daemon's own (root and the system app); the Terminal offers it only to the PC's
  administrators.

Errors: `bad_request` (size out of range), `exec_failed` (`message` says why).

### `resize`

`{"id":8,"cmd":"resize","rows":40,"cols":120}` + the pty master fd -> `{"id":8,"ok":true}`

Sets the terminal size (`TIOCSWINSZ`; the command gets SIGWINCH). Errors: `no_fd`, `bad_request`.

### `apps`

The container's applications: the `*.desktop` files of the XDG data folders of its user, best first (an id
found first hides the same id further on, whatever that file says, so a `Hidden=true` copy in the home
hides a system entry):

1. `XDG_DATA_HOME`, default `~/.local/share` (the home is Android's storage, read also while the container
   is stopped),
2. `XDG_DATA_DIRS`, default `/usr/local/share:/usr/share`,
3. Flatpak's exports, `/var/lib/flatpak/exports/share` and `/var/lib/flatpak-user/exports/share`.

`XDG_DATA_HOME` and `XDG_DATA_DIRS` come from the container's `/etc/environment` (`KEY=value`, `$HOME/...`
allowed) when it sets them. The container does not have to be running.

`{"id":9,"cmd":"apps","name":"debian","locale":"pt_BR","version":2,"all":true}` ->

```json
{"id":9,"ok":true,"apps":[
  {"id":"org.gnome.TextEditor","name":"Editor de texto","exec":"gnome-text-editor %U",
   "argv":["gnome-text-editor"],"icon":"org.gnome.TextEditor",
   "icon_path":"/usr/share/icons/hicolor/scalable/apps/org.gnome.TextEditor.svg","icon_format":"svg",
   "terminal":false,"categories":["GNOME","GTK","Utility","TextEditor"],
   "exec_args":["gnome-text-editor","%U"],"keywords":["Texto","Editor"],"mime_types":["text/plain"],
   "startup_wm_class":null,"path":null,"no_display":false,"multi_window":false,
   "file":"/usr/share/applications/org.gnome.TextEditor.desktop","source":"system","flatpak":null,
   "actions":[{"id":"new-window","name":"Nova janela","exec":"gnome-text-editor --new-window",
               "argv":["gnome-text-editor","--new-window"],"exec_args":["gnome-text-editor","--new-window"],
               "icon":""}]}
]}
```

Arguments: `locale` (optional) picks the translations; `version` (optional, default 1) is the reply's
version: 1 gives the fields up to `categories`, exactly as before, 2 adds the rest; `all`
(optional, default `false`) also lists the `NoDisplay=true` entries, which open files without a launcher
entry. A daemon older than this ignores both and answers version 1: clients fall back to `argv`.

- Only `Type=Application` entries with `Name` and `Exec`, without `Hidden=true`, whose `TryExec` program
  exists (an absolute path, or found in the `PATH` of `exec`, the container's `/etc/environment` one when it
sets it, plus Flatpak's `exports/bin`), and
  without `OnlyShowIn` (containers have no `XDG_CURRENT_DESKTOP`, so `NotShowIn` hides nothing).
  `NoDisplay=true` ones only with `all`. Sorted by `id`.
- `id` is the desktop file id (file name without `.desktop`).
- `multi_window` (2): the desktop file says `SingleMainWindow=false`, so a second launch may open a second window.
- `name`, `keywords` and each action's `name`: `Key[<ll_CC@mod>]`, else `Key[<ll_CC>]`, else
  `Key[<ll>]`, else `Key`.
- `argv`: `Exec` split by the Desktop Entry quoting rules, field codes (`%f %F %u %U %i %c %k`...)
  removed, `%%` turned into `%`. Run it with `exec`.
- `exec_args` (2): the same words with the field codes kept where they are (also inside a word,
  `--file=%f`) and a literal percent sign written `%%`. The client fills them: `%f` one path, `%F` the
  paths as separate words, `%u`/`%U` the same as `file://` URIs, `%i` `--icon <Icon>` (nothing without an
  icon), `%c` the name, `%k` `file`, `%%` `%`; the deprecated codes go away. Empty when `Exec` is malformed.
- `keywords`, `mime_types`, `categories`: the `;` lists of `Keywords`, `MimeType` and `Categories`.
- `startup_wm_class`: `StartupWMClass`, the `app_id` (Wayland) or `WM_CLASS` (X11) of the app's windows
  when it is not the desktop id; `path`: `Path`, the folder to run it in; both `null` when not set.
- `terminal`: `Terminal=true`, a program for a terminal (the compositor opens it in a Terminal tab).
- `no_display` (2): `NoDisplay=true`, listed only with `all`.
- `file` (2): the desktop file inside the container. `source` (2): where it comes from, which says how it is
  uninstalled: `"user"` (the home), `"system"` (the distro's packages, or `/usr/local`), `"flatpak"` or
  `"flatpak-user"`. `flatpak`: the Flatpak app id (`X-Flatpak`), or `null`.
- `actions` (2): the `[Desktop Action <id>]` groups `Actions` names, in its order, with a `Name` and an
  `Exec` (at most 8): `id`, `name`, `exec`, `argv`, `exec_args` as above, and `icon` (the name as written).
- `icon_path`: a path inside the container: `Icon` when it is absolute, else the best file found in each
  data folder's `icons/hicolor/<size>/apps/` (PNG of 96 px or more preferred, the largest PNG first),
  `scalable/apps` (SVG), then smaller PNGs, then `pixmaps`. Links are followed inside the container's root
  (the home's inside the home). `icon_path` and `icon_format` (`"png"`, `"svg"` or `"xpm"`) are `null`
  when nothing was found.

Errors: `not_found`.

### `icon`

The icon file of an app, opened read-only.

`{"id":10,"cmd":"icon","name":"debian","app":"org.gnome.TextEditor"}` or
`{"id":10,"cmd":"icon","name":"debian","path":"/usr/share/pixmaps/foo.png"}` ->
`{"id":10,"ok":true,"fd":true,"format":"svg","size":4182}` + the fd.

`app` is any id `apps` lists with `all`. `path` must end in `.png`, `.svg` or `.xpm` and is resolved inside
the container's root, or inside the home for a path under `/home/<user>` (symbolic links never leave
either). At most 4 MiB. Errors: `not_found`, `no_icon`, `bad_request`.

### `stats`

`{"id":11,"cmd":"stats","name":"debian"}` ->

```json
{"id":11,"ok":true,"state":"running","memory_bytes":73400320,"cpu_usec":1834000,"pids":7,"disk_bytes":412000000}
```

`memory_bytes` (cgroup `memory.current`), `cpu_usec` (`cpu.stat` `usage_usec`) and `pids`
(`pids.current`, or the number of processes) are `null` when the container is stopped or the value cannot
be read. `disk_bytes` is the space the container's files use. Errors: `not_found`.

### `usb_list`

The USB devices of the machine (hubs left out) that a container can be given.

`{"id":12,"cmd":"usb_list"}` ->

```json
{"id":12,"ok":true,"devices":[
  {"bus":1,"dev":4,"vendor":"1a86","product":"5512","name":"USB UART","storage":false,
   "android_mounted":false,"container":null,"automatic":true}
]}
```

- `bus` and `dev` are the numbers of `/dev/bus/usb/BBB/DDD`; `vendor` and `product` are the hexadecimal ids.
- `storage`: the device has a mass storage interface. `android_mounted`: Android has a file system of one of its
  disks mounted, so it cannot be given (see `usb_share`).
- `container`: the name of the caller's container that holds a storage device, or `null`.
- `automatic`: not storage, so every running container with the `usb` class has it already (README, "Devices").
  `container` is then `null`.

### `usb_share`

Gives the whole USB device to a running container, as the node `/dev/bus/usb/BBB/DDD` at the same path, so libusb
programs (flashrom, Arduino and phone tools) work in it. The container's user (uid 1000) opens it read and
write. The serial ports (`/dev/ttyUSBN`, `/dev/ttyACMN`) and HID raw nodes (`/dev/hidrawN`) of the device's interfaces
that the host has go with it, at the same paths (Arduino's upload, esptool, minicom, FIDO2 keys in a browser); no other
node is given, and the nodes on the host keep their owner and mode (the container gets an id-mapped clone of each
node's mount, which the daemon detaches to take it back).

`{"id":13,"cmd":"usb_share","name":"debian","bus":1,"dev":4}` -> `{"id":13,"ok":true}`

The sharing ends when the device is unplugged (a device plugged back has a new `dev` and is shared again by a new
request), when the container stops, and on `usb_unshare`. Sharing a device the container already holds
succeeds. A device that is not storage is not one container's alone (the `usb` class gives it to all). Errors:
`not_found`, `not_running`, `no_device`, `disabled` (the container's `usb` class is off), `busy` (another container
holds the storage device, or Android has a
file system of one of its disks mounted: use `disk_share` after Android let go of the drive), `share_failed`,
`unsupported`, `bad_request`.

### `usb_unshare`

`{"id":14,"cmd":"usb_unshare","name":"debian","bus":1,"dev":4}` -> `{"id":14,"ok":true}`

Removes the node, and the serial ports and HID raw nodes that came with it, from the container. Succeeds when the
container does not hold it. Errors: `not_found`,
`share_failed`, `bad_request`.

### `disk_list`

The disks on USB (`sd` names) and their partitions.

`{"id":15,"cmd":"disk_list"}` ->

```json
{"id":15,"ok":true,"disks":[
  {"name":"sda","bytes":32010928128,"model":"SanDisk Cruzer","partitions":["sda1","sda2"],
   "android_mounted":true,"container":null}
]}
```

`android_mounted`: Android has a file system of the disk mounted. `container`: the caller's container that holds the
disk, or `null`.

### `disk_share`

Gives a whole disk to a running container as `/dev/sdX` and `/dev/sdXN`, readable and writable by the container's
user (the same id-mapped clone as `usb_share`; the nodes on the host keep their owner and mode), so `fdisk`, `dd`
and formatting work there, and `mount` through a FUSE driver. A program that writes the disk and closes it makes the
daemon read the partition table again, and the nodes of partitions that appear or go away follow in the container.

`{"id":16,"cmd":"disk_share","name":"debian","disk":"sda"}` -> `{"id":16,"ok":true}`

Android must have let go of the disk (the Terminal app unmounts its volumes through vold first): a disk with a
mounted file system is refused with `busy`, which is how the two systems never have the same file system
mounted. The sharing ends when the disk is unplugged, when the container stops, and on `disk_unshare`. Errors:
`not_found`, `not_running`, `no_device`, `busy`, `share_failed`, `unsupported`, `bad_request`.

### `disk_unshare`

`{"id":17,"cmd":"disk_unshare","name":"debian","disk":"sda"}` -> `{"id":17,"ok":true}`

Removes the disk's nodes from the container. Refused with `busy` while the container has a file system of the disk
mounted (a FUSE mount): unmount it there first. Succeeds when the container does not hold the disk. The caller
gives the volumes back to vold afterwards. Errors: `not_found`, `busy`, `share_failed`, `bad_request`.

## Error codes

| code | meaning |
| --- | --- |
| `bad_request` | not JSON, missing or wrong argument, unknown command |
| `bad_name` | the container name is not valid |
| `bad_user` | the user name is not valid, or `exec` asked for another user |
| `not_found` | no container with that name for this Android user |
| `exists` | a container with that name already exists |
| `running` | the container must be stopped first |
| `no_fd` | the request needs an fd and none was attached |
| `bad_archive` | the fd is not a tar stream, or an entry could not be extracted |
| `no_space` | the disk is full |
| `start_failed` | the container could not be started |
| `exec_failed` | the command could not be run |
| `provision_failed` | the sound and graphics packages could not be installed |
| `provision_offline` | the same, because the package lists or the packages could not be downloaded |
| `provision_keys` | the same, because a package signature could not be checked (an old keyring) |
| `provision_refused` | the same, because the package manager refused the sound packages |
| `no_icon` | the app has no icon file |
| `not_running` | the container must be running |
| `no_device` | no such USB device or disk |
| `busy` | the device or disk is held by another container, Android has a file system of it mounted, or the container still has one mounted |
| `share_failed` | the device nodes could not be given to or taken from the container |
| `unsupported` | this system cannot share devices (host trials) |
| `io` | anything else that failed on the daemon's side |

## Container layout (for reference)

- Files: `/data/linux/<userId>/<name>/rootfs` and `/data/linux/<userId>/<name>/config.json`.
- Ids: container uid/gid `n` (0..65535) is host uid/gid `2000000000 + userId * 100000 + n` (below 2^31: netd routes only uids up to 2147483647).
- Shared with the container: `/data/media/<userId>` on `/home/<user>`, `/data/misc/pc-wayland/<userId>` on
  `/run/pc-wayland`, `/dev/dri`, `/dev/snd` and `/dev/fuse` when present, `/system/fonts` and `/product/fonts` on
  `/run/pc-fonts/system` and `/run/pc-fonts/product` (read-only), the host network.
- Sound pipes: before every start the daemon makes `/data/misc/pc-wayland/<userId>/audio` (0711) and in it the FIFOs
  `<name>.out` (the container's PipeWire sink writes S16LE, 48 kHz, stereo) and `<name>.in` (the compositor writes the
  microphone, S16LE, 48 kHz, mono), 0666, owned by the user's system uid like the folder; it removes them with the
  container (`delete`) or its old name (`rename`). The compositor plays and records them (PcWayland's README, "Audio").
- The compositor puts its socket at `/data/misc/pc-wayland/<userId>/wayland-0` (mode 0666, since the
  container's uids are not Android uids). pc-containerd makes that directory when the user's system uid
  connects (the compositor at login, before its first request) and at every container start, and puts it
  right when it differs (never following a link): owner and group the user's system uid (`userId * 100000 + 1000`), mode
  0711. Its parent `/data/misc/pc-wayland` is root's, 0711.
