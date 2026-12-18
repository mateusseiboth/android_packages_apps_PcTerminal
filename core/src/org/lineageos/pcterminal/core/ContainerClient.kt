package org.lineageos.pcterminal.core

import java.io.IOException

/**
 * One connection to pc-containerd. [F] is how the platform holds a file descriptor (FileDescriptor on
 * Android). Implementations block; call them off the main thread.
 */
interface Transport<F> {
    /** Sends one line, with fd attached to its bytes when not null. */
    fun send(line: String, fd: F?)

    /** The next line without its newline, or null when the daemon hung up. */
    fun readLine(): String?

    /** The fd that came with the last line read, once. */
    fun takeFd(): F?
}

/** The requests of containerd/PROTOCOL.md. */
class ContainerClient<F>(private val transport: Transport<F>) {
    private var nextId = 1L

    fun list(): DaemonResult<List<Container>> = request(mapOf("cmd" to "list")) { reply ->
        (reply["containers"] as? List<*>).orEmpty().mapNotNull { (it as? Map<*, *>)?.toContainer() }
    }

    fun create(
        name: String,
        distro: String,
        release: String,
        user: String,
        source: F,
        isOwnHome: Boolean = false,
        onProgress: (Long, Long) -> Unit,
    ): DaemonResult<Container> = request(
            mapOf("cmd" to "create", "name" to name, "distro" to distro, "release" to release, "user" to user, "own_home" to isOwnHome),
            fd = source,
            onEvent = { onProgress(it.long("bytes") ?: 0, it.long("files") ?: 0) },
        ) { reply -> reply.containerOf() }

    /** [vpn] is the active VPN when the caller knows it ([VpnNetwork.NONE] for none); null leaves the policy as it is. */
    fun start(name: String, dns: List<String>, vpn: VpnNetwork? = null): DaemonResult<Unit> =
        request(mapOf("cmd" to "start", "name" to name) + dnsMembers(dns, vpn)) { }

    /** The network changed: the running containers get its name servers and the VPN policy follows [vpn]. */
    fun network(dns: List<String>, vpn: VpnNetwork): DaemonResult<Unit> =
        request(mapOf("cmd" to "network") + dnsMembers(dns, vpn)) { }

    /**
     * Installs the sound and graphics packages (README, "Sound and graphics"), starting the container when it is
     * stopped. Blocks until they are in or the daemon gives up, which takes minutes.
     */
    fun provision(name: String, dns: List<String>, vpn: VpnNetwork? = null): DaemonResult<Unit> =
        request(mapOf("cmd" to "provision", "name" to name) + dnsMembers(dns, vpn)) { }

    fun features(update: FeaturesUpdate = FeaturesUpdate()): DaemonResult<Features> {
        val members = listOfNotNull(
            update.isGamepads?.let { "gamepads" to it },
            update.isKvm?.let { "kvm" to it },
            update.isVpnFollowed?.let { "vpn" to if (it) "follow" else "bypass" },
            update.isScreenReader?.let { "screen_reader" to it },
        ).toMap()
        return request(mapOf("cmd" to "features") + members) { reply ->
            Features(
                reply["gamepads"] != false,
                reply["kvm"] != false,
                reply["vpn"] != "bypass",
                reply["screen_reader"] == true,
                reply["kvm_available"] == true,
                reply.long("gamepad_nodes")?.toInt() ?: 0,
            )
        }
    }

    private fun dnsMembers(dns: List<String>, vpn: VpnNetwork?): Map<String, Any?> =
        (if (dns.isEmpty()) emptyMap() else mapOf("dns" to dns)) +
            (if (vpn == null) emptyMap() else mapOf("vpn_net_id" to vpn.netId, "vpn_dns" to vpn.dns))

    /** The stopped container as a zstd archive into [target], a file opened for writing; [onProgress] gets tar bytes and files. */
    fun exportContainer(name: String, target: F, onProgress: (Long, Long) -> Unit): DaemonResult<Unit> = request(
        mapOf("cmd" to "export", "name" to name),
        fd = target,
        onEvent = { onProgress(it.long("bytes") ?: 0, it.long("files") ?: 0) },
    ) { }

    /** A container made from the archive in [source]; [name] replaces the one the archive carries. */
    fun importContainer(source: F, name: String?, onProgress: (Long, Long) -> Unit): DaemonResult<Container> = request(
        mapOf("cmd" to "import") + (if (name == null) emptyMap() else mapOf("name" to name)),
        fd = source,
        onEvent = { onProgress(it.long("bytes") ?: 0, it.long("files") ?: 0) },
    ) { reply -> reply.containerOf() }

    /** Stops the export or import this connection is running; its reply (error cancelled) still arrives. */
    fun cancel() {
        try {
            transport.send("{\"id\":0,\"cmd\":\"cancel\"}\n", null)
        } catch (e: IOException) {
            // The daemon is gone: nothing left to cancel.
        }
    }

    fun stop(name: String): DaemonResult<Unit> = request(mapOf("cmd" to "stop", "name" to name)) { }

    fun delete(name: String): DaemonResult<Unit> = request(mapOf("cmd" to "delete", "name" to name)) { }

    fun rename(name: String, newName: String): DaemonResult<Container> =
        request(mapOf("cmd" to "rename", "name" to name, "new_name" to newName)) { reply -> reply.containerOf() }

    /** The login shell, or [argv] (a Linux app made for a terminal) run in [cwd] when given. */
    fun openShell(
        name: String,
        rows: Int,
        cols: Int,
        asRoot: Boolean = false,
        argv: List<String>? = null,
        cwd: String? = null,
    ): DaemonResult<Shell<F>> {
        val user = if (asRoot) mapOf("user" to "root") else emptyMap()
        val command = listOfNotNull(argv?.let { "argv" to it }, cwd?.let { "cwd" to it }).toMap()
        return request(mapOf("cmd" to "exec", "name" to name, "pty" to true, "rows" to rows, "cols" to cols) + user + command) { reply ->
            Shell(reply.long("pid") ?: 0, transport.takeFd() ?: throw IOException("no pty"))
        }
    }

    /** A shell on Android itself as the shell user, as adb shell gives it; su takes it to root. */
    fun openAndroidShell(rows: Int, cols: Int): DaemonResult<Shell<F>> =
        request(mapOf("cmd" to "android_shell", "rows" to rows, "cols" to cols)) { reply ->
            Shell(reply.long("pid") ?: 0, transport.takeFd() ?: throw IOException("no pty"))
        }

    fun resize(pty: F, rows: Int, cols: Int): DaemonResult<Unit> =
        request(mapOf("cmd" to "resize", "rows" to rows, "cols" to cols), fd = pty) { }

    fun stats(name: String): DaemonResult<ContainerStats> = request(mapOf("cmd" to "stats", "name" to name)) { reply ->
        ContainerStats(
            ContainerState.fromCode(reply["state"]),
            reply.long("memory_bytes"),
            reply.long("cpu_usec"),
            reply.long("pids"),
            reply.long("disk_bytes"),
        )
    }

    fun usbDevices(): DaemonResult<List<UsbDevice>> = request(mapOf("cmd" to "usb_list")) { reply ->
        (reply["devices"] as? List<*>).orEmpty().mapNotNull { (it as? Map<*, *>)?.toUsbDevice() }
    }

    fun shareUsbDevice(name: String, device: UsbDevice): DaemonResult<Unit> =
        request(mapOf("cmd" to "usb_share", "name" to name, "bus" to device.bus, "dev" to device.dev)) { }

    fun unshareUsbDevice(name: String, device: UsbDevice): DaemonResult<Unit> =
        request(mapOf("cmd" to "usb_unshare", "name" to name, "bus" to device.bus, "dev" to device.dev)) { }

    fun usbDisks(): DaemonResult<List<UsbDisk>> = request(mapOf("cmd" to "disk_list")) { reply ->
        (reply["disks"] as? List<*>).orEmpty().mapNotNull { (it as? Map<*, *>)?.toUsbDisk() }
    }

    fun shareDisk(name: String, disk: String): DaemonResult<Unit> =
        request(mapOf("cmd" to "disk_share", "name" to name, "disk" to disk)) { }

    fun unshareDisk(name: String, disk: String): DaemonResult<Unit> =
        request(mapOf("cmd" to "disk_unshare", "name" to name, "disk" to disk)) { }

    private fun <T> request(
        fields: Map<String, Any?>,
        fd: F? = null,
        onEvent: (Map<*, *>) -> Unit = {},
        build: (Map<*, *>) -> T,
    ): DaemonResult<T> = try {
        val id = nextId++
        transport.send(Json.write(mapOf("id" to id) + fields) + "\n", fd)
        readReply(onEvent, build)
    } catch (e: IOException) {
        DaemonResult.Failed(ContainerError.UNREACHABLE)
    }

    private fun <T> readReply(onEvent: (Map<*, *>) -> Unit, build: (Map<*, *>) -> T): DaemonResult<T> {
        while (true) {
            val line = transport.readLine() ?: return DaemonResult.Failed(ContainerError.UNREACHABLE)
            val reply = Json.parseOrNull(line) as? Map<*, *> ?: return DaemonResult.Failed(ContainerError.IO)
            if (reply.containsKey("event")) {
                onEvent(reply)
                continue
            }
            if (reply["ok"] != true) return DaemonResult.Failed(ContainerError.fromCode(reply["error"]))
            return DaemonResult.Ok(build(reply))
        }
    }
}

private fun Map<*, *>.long(key: String): Long? = (this[key] as? Number)?.toLong()

private fun Map<*, *>.containerOf(): Container =
    (this["container"] as? Map<*, *>)?.toContainer() ?: throw IOException("no container in the reply")

private fun Map<*, *>.toContainer(): Container? {
    val name = this["name"] as? String ?: return null
    return Container(
        name,
        this["distro"] as? String ?: "",
        this["release"] as? String ?: "",
        long("created") ?: 0,
        this["user"] as? String ?: "",
        ContainerState.fromCode(this["state"]),
        this["own_home"] == true,
    )
}

private fun Map<*, *>.toUsbDevice(): UsbDevice? {
    val bus = long("bus")?.toInt() ?: return null
    val dev = long("dev")?.toInt() ?: return null
    return UsbDevice(
        bus,
        dev,
        this["vendor"] as? String ?: "",
        this["product"] as? String ?: "",
        this["name"] as? String ?: "",
        this["storage"] == true,
        this["android_mounted"] == true,
        this["container"] as? String,
    )
}

private fun Map<*, *>.toUsbDisk(): UsbDisk? {
    val name = this["name"] as? String ?: return null
    return UsbDisk(
        name,
        long("bytes") ?: 0,
        this["model"] as? String ?: "",
        (this["partitions"] as? List<*>).orEmpty().filterIsInstance<String>(),
        this["android_mounted"] == true,
        this["container"] as? String,
    )
}
