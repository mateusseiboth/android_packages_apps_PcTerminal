package org.lineageos.pcterminal.core

enum class ContainerState(val code: String) {
    RUNNING("running"),
    STOPPED("stopped");

    companion object {
        fun fromCode(code: Any?) = entries.firstOrNull { it.code == code } ?: STOPPED
    }
}

data class Container(
    val name: String,
    val distro: String,
    val release: String,
    val created: Long,
    val user: String,
    val state: ContainerState,
    /** /home/<user> is the container's own folder; Android's files are in /mnt/android (README, "Own home"). */
    val isOwnHome: Boolean = false,
)

data class ContainerStats(
    val state: ContainerState,
    val memoryBytes: Long?,
    val cpuUsec: Long?,
    val pids: Long?,
    val diskBytes: Long?,
)

/** A USB device of the machine; [container] is the one that holds it (README, "USB devices and drives"). */
data class UsbDevice(
    val bus: Int,
    val dev: Int,
    val vendor: String,
    val product: String,
    val name: String,
    val isStorage: Boolean,
    val isAndroidMounted: Boolean,
    val container: String?,
) {
    /** The id as lsusb writes it. */
    val id: String get() = "$vendor:$product"
}

/** A disk on USB (`sda`) with its partitions; [isAndroidMounted] when Android has a file system of it mounted. */
data class UsbDisk(
    val name: String,
    val bytes: Long,
    val model: String,
    val partitions: List<String>,
    val isAndroidMounted: Boolean,
    val container: String?,
)

/** The active VPN's network id (netd's, 0 when there is none) and its name servers (README, "Network and VPN"). */
data class VpnNetwork(val netId: Int, val dns: List<String>) {
    companion object {
        val NONE = VpnNetwork(0, emptyList())
    }
}

/** The switches of the containers (README, "Gamepads, KVM and the VPN") and what the host has for them. */
data class Features(
    val isGamepads: Boolean,
    val isKvm: Boolean,
    val isVpnFollowed: Boolean,
    val isScreenReader: Boolean,
    val isKvmAvailable: Boolean,
    val gamepadNodes: Int,
)

/** A change of the switches: only the members that are not null are sent. */
data class FeaturesUpdate(val isGamepads: Boolean? = null, val isKvm: Boolean? = null, val isVpnFollowed: Boolean? = null, val isScreenReader: Boolean? = null)

/** A shell on a pty: its pid inside the container and the pty master. */
data class Shell<F>(val pid: Long, val pty: F)

/** The daemon's error codes (PROTOCOL.md), plus UNREACHABLE when it cannot be talked to. */
enum class ContainerError(val code: String) {
    BAD_REQUEST("bad_request"),
    BAD_NAME("bad_name"),
    BAD_USER("bad_user"),
    NOT_FOUND("not_found"),
    EXISTS("exists"),
    RUNNING("running"),
    NO_FD("no_fd"),
    BAD_ARCHIVE("bad_archive"),
    NO_SPACE("no_space"),
    START_FAILED("start_failed"),
    EXEC_FAILED("exec_failed"),
    NO_ICON("no_icon"),
    NOT_RUNNING("not_running"),
    NO_DEVICE("no_device"),
    BUSY("busy"),
    SHARE_FAILED("share_failed"),
    UNSUPPORTED("unsupported"),
    PROVISION_FAILED("provision_failed"),
    PROVISION_OFFLINE("provision_offline"),
    PROVISION_KEYS("provision_keys"),
    PROVISION_REFUSED("provision_refused"),
    IO("io"),
    CANCELLED("cancelled"),
    UNREACHABLE("unreachable"),

    /** Not a daemon code: vold did not let go of a drive, so the app did not ask for it to be shared. */
    UNMOUNT_FAILED("unmount_failed");

    companion object {
        fun fromCode(code: Any?) = entries.firstOrNull { it.code == code } ?: IO
    }
}

private val PROVISION_REASONS = setOf(ContainerError.PROVISION_OFFLINE, ContainerError.PROVISION_KEYS, ContainerError.PROVISION_REFUSED)

/** What a failed provision tells the person: the reason the daemon found, else only that it failed. */
fun ContainerError.toProvisionError(): ContainerError = takeIf { it in PROVISION_REASONS } ?: ContainerError.PROVISION_FAILED

sealed interface DaemonResult<T> {
    data class Ok<T>(val value: T) : DaemonResult<T>
    data class Failed<T>(val error: ContainerError) : DaemonResult<T>
}

fun <T> DaemonResult<T>.valueOrNull(): T? = (this as? DaemonResult.Ok)?.value
