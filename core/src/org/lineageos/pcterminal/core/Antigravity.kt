package org.lineageos.pcterminal.core

/**
 * Contract between Google Antigravity (`com.google.android.apps.antigravity`) and Android's AVF terminal
 * interface (`com.android.virtualization.terminal.*`), backed by a PcTerminal Linux container.
 */
object Antigravity {
    const val PACKAGE = "com.google.android.apps.antigravity"
    const val GOOGLE_ANTIGRAVITY_CERT_SHA256 = "618fbe3ba053b7bc58d8b0e9899af7074af6f8a4005b4980d91d8ea842813215"
    val GOOGLE_ANTIGRAVITY_CERT_SHA256_BYTES: ByteArray = decodeHex(GOOGLE_ANTIGRAVITY_CERT_SHA256)

    const val PROVIDER_AUTHORITY = "com.android.virtualization.terminal.provider"
    const val URI_VM_STATUS = "content://com.android.virtualization.terminal.provider/vm_status"
    const val ACTION_SHARE_DIRECTORY = "com.android.virtualization.terminal.action.SHARE_DIRECTORY"
    const val SCHEME_ANDROID_TERMINAL = "android-terminal"
    const val HOST_START = "start"

    const val METHOD_GET_VM_STATUS = "getVmStatus"
    const val METHOD_SET_AUTO_PORT_FORWARD = "setAutoPortForwardEnabled"
    const val METHOD_START_VM = "startVm"
    const val METHOD_PREPARE_DIRECTORY_SHARE = "prepareDirectoryShare"

    const val KEY_IS_INSTALLED = "is_installed"
    const val KEY_IS_RUNNING = "is_running"
    const val KEY_IS_INSTALLING = "is_installing"
    const val KEY_IS_FOREGROUND = "is_foreground"
    const val KEY_RESULT = "result"
    const val KEY_SSH_KEY = "ssh_key"
    const val KEY_SSH_PORT = "ssh_port"

    const val DEFAULT_SSH_PORT = 2222
    const val MIN_SSH_PORT = 1024
    const val MAX_SSH_PORT = 65535

    private val SSH_KEY_PREFIXES = listOf("ssh-", "ecdsa-", "sk-")

    fun isAuthorizedCaller(callingPackage: String?, hasTrustedCertificate: Boolean): Boolean =
        callingPackage == PACKAGE && hasTrustedCertificate

    /** Validates an OpenSSH public key line, returning the trimmed key or null if malformed. */
    fun validateSshPublicKey(raw: String): String? {
        val trimmed = raw.trim()
        if (trimmed.isEmpty()) return null
        if (SSH_KEY_PREFIXES.none { trimmed.startsWith(it) }) return null
        if (trimmed.any { it.code !in 0x20..0x7e }) return null
        return trimmed
    }

    fun isValidSshPort(port: Int): Boolean = port in MIN_SSH_PORT..MAX_SSH_PORT

    /**
     * Parses `SSH_PUB_KEY` and optional `SSH_PORT` from Antigravity's `setup_terminal.sh`. Tolerant of the usual
     * shell forms (`export`, `readonly`, `declare -r`, `local`, `${VAR:-default}`, a trailing `;` or `&&`); the first
     * valid assignment wins. Without a usable `SSH_PUB_KEY`, the first OpenSSH public key written anywhere in the
     * script is used.
     */
    fun parseSetupScript(script: String): SetupScriptConfig? {
        val sshKey = findAssignments(script, "SSH_PUB_KEY")
            .mapNotNull { rhs -> parseBashQuotedString(rhs)?.let(::expandDefault)?.let(::validateSshPublicKey) }
            .firstOrNull()
            ?: findBareSshKey(script)
            ?: return null
        val ports = findAssignments(script, "SSH_PORT").toList()
        if (ports.isEmpty()) return SetupScriptConfig(sshKey, DEFAULT_SSH_PORT)
        val sshPort = ports.firstNotNullOfOrNull(::parsePortValue) ?: return null
        return SetupScriptConfig(sshKey, sshPort)
    }

    /** Size and variable names of a setup script, for the log: no values, so no key lands in logcat. */
    fun describeSetupScript(script: String): String {
        val names = script.lineSequence()
            .mapNotNull { ASSIGNMENT_NAME.find(it)?.groupValues?.get(1) }
            .distinct()
            .joinToString(", ")
        return "${script.toByteArray(Charsets.UTF_8).size} bytes, assignments: ${names.ifEmpty { "none" }}"
    }

    private fun decodeHex(hex: String): ByteArray {
        require(hex.length % 2 == 0) { "Odd hex length" }
        return ByteArray(hex.length / 2) { index ->
            hex.substring(index * 2, index * 2 + 2).toInt(16).toByte()
        }
    }

    private fun findAssignments(script: String, varName: String): Sequence<String> {
        val prefix = "$varName="
        return script.lineSequence()
            .map { stripDeclaration(it.trimStart()) }
            .filter { it.startsWith(prefix) }
            .map { it.substring(prefix.length) }
    }

    // `export`, `readonly`, `local`, `declare -r` and `typeset -x` in front of an assignment.
    private fun stripDeclaration(line: String): String = DECLARATION.find(line)?.let { line.substring(it.range.last + 1) } ?: line

    // `${VAR:-value}`, `${VAR-value}`, `${VAR:=value}`: the script's own default is the value it means.
    private fun expandDefault(value: String): String = DEFAULT_EXPANSION.matchEntire(value.trim())?.groupValues?.get(1) ?: value

    private fun findBareSshKey(script: String): String? = BARE_SSH_KEY.find(script)?.value?.let(::validateSshPublicKey)

    private fun isAllowedTail(tail: String): Boolean = tail.isEmpty() || ALLOWED_TAILS.any { tail.startsWith(it) }

    private fun parseBashQuotedString(rhs: String): String? {
        val trimmed = rhs.trimStart()
        if (trimmed.isEmpty()) return null
        val quote = trimmed[0]
        if (quote != '\'' && quote != '"') return takeUnquotedWord(trimmed)
        val out = StringBuilder()
        var i = 1
        while (i < trimmed.length) {
            val ch = trimmed[i]
            if (quote == '\'') {
                if (ch == '\'' && trimmed.startsWith("'\\''", i)) {
                    out.append('\'')
                    i += 4
                    continue
                }
                if (ch == '\'') {
                    return out.toString().takeIf { isAllowedTail(trimmed.substring(i + 1).trim()) }
                }
                out.append(ch)
                i++
            } else {
                if (ch == '\\' && i + 1 < trimmed.length) {
                    out.append(trimmed[i + 1])
                    i += 2
                    continue
                }
                if (ch == '"') {
                    return out.toString().takeIf { isAllowedTail(trimmed.substring(i + 1).trim()) }
                }
                out.append(ch)
                i++
            }
        }
        return null
    }

    private fun parsePortValue(rhs: String): Int? {
        val trimmed = rhs.trim()
        val token = when {
            trimmed.startsWith("\"") -> parseSimpleQuoted(trimmed, '"') ?: return null
            trimmed.startsWith("'") -> parseSimpleQuoted(trimmed, '\'') ?: return null
            else -> takeUnquotedWord(trimmed)
        }
        val port = expandDefault(token).trim().toIntOrNull() ?: return null
        return port.takeIf(::isValidSshPort)
    }

    private fun parseSimpleQuoted(s: String, quote: Char): String? {
        val end = s.indexOf(quote, startIndex = 1)
        if (end < 0) return null
        if (!isAllowedTail(s.substring(end + 1).trim())) return null
        return s.substring(1, end)
    }

    // An unquoted word ends at a blank, `#` or `;`, except inside `${...}`.
    private fun takeUnquotedWord(s: String): String {
        if (s.startsWith("\${")) {
            val end = s.indexOf('}')
            if (end > 0) return s.substring(0, end + 1)
        }
        return s.takeWhile { !it.isWhitespace() && it != '#' && it != ';' }
    }

    private val DECLARATION = Regex("""^(?:(?:export|readonly|local|declare|typeset)(?:\s+-[A-Za-z]+)*\s+)+""")
    private val ASSIGNMENT_NAME = Regex("""^\s*(?:(?:export|readonly|local|declare|typeset)(?:\s+-[A-Za-z]+)*\s+)*([A-Za-z_][A-Za-z0-9_]*)=""")
    private val DEFAULT_EXPANSION = Regex("""^\$\{[A-Za-z_][A-Za-z0-9_]*:?[-=](.*)\}$""")
    private val BARE_SSH_KEY = Regex("""(?:ssh-[a-z0-9-]+|ecdsa-sha2-[a-z0-9-]+|sk-[A-Za-z0-9@.-]+)\s+[A-Za-z0-9+/]{16,}={0,3}(?:[ \t]+[^\s'"`;]+)?""")
    private val ALLOWED_TAILS = listOf("#", ";", "&&", "||")
}

/** Parsed SSH configuration from Antigravity's `setup_terminal.sh`. */
data class SetupScriptConfig(val sshKey: String, val sshPort: Int)

/** Status bundle returned to Antigravity for [Antigravity.METHOD_GET_VM_STATUS]. */
data class VmStatus(
    val isInstalled: Boolean,
    val isRunning: Boolean,
    val isInstalling: Boolean = false,
    val isForeground: Boolean = false,
) {
    companion object {
        val ABSENT = VmStatus(isInstalled = false, isRunning = false)
    }
}

/**
 * Pure-Kotlin coordinator behind `AntigravityProvider` and `AntigravityActivity`.
 * Reads VM status without side effects and wakes the configured container on demand via `antigravity`.
 */
object AntigravityBridge {
    fun <F> queryVmStatus(client: ContainerClient<F>): VmStatus {
        val target = client.features().valueOrNull()?.antigravity ?: return VmStatus.ABSENT
        val containers = client.list().valueOrNull() ?: return VmStatus.ABSENT
        val container = containers.firstOrNull { it.name == target } ?: return VmStatus.ABSENT
        return VmStatus(isInstalled = true, isRunning = container.state == ContainerState.RUNNING)
    }

    /** Starts the chosen container; null when it is up, else the daemon's error ([ContainerError.NOT_FOUND]: none chosen). */
    fun <F> startVm(
        client: ContainerClient<F>,
        dns: List<String>,
        vpn: VpnNetwork?,
        sshKey: String? = null,
        sshPort: Int? = null,
    ): ContainerError? = client.startAntigravity(dns, vpn, sshKey, sshPort).errorOrNull()

    fun <F> prepareDirectoryShare(
        client: ContainerClient<F>,
        dns: List<String>,
        vpn: VpnNetwork?,
    ): ContainerError? = client.startAntigravity(dns, vpn).errorOrNull()

    /** Makes [name] the container that serves Antigravity (Settings -> Google Antigravity). */
    fun <F> chooseContainer(client: ContainerClient<F>, name: String): ContainerError? =
        client.features(FeaturesUpdate(antigravity = name)).errorOrNull()

    /**
     * The container Antigravity's setup offers first, so a person with Linux already installed reuses it instead of
     * installing a second one (#776): the only one, else a running one, else the first. Null without containers.
     */
    fun findSuggestedContainer(containers: List<Container>): String? =
        (containers.firstOrNull { it.state == ContainerState.RUNNING } ?: containers.firstOrNull())?.name

    /** No container is chosen for Antigravity, or the chosen one is gone: the person picks or installs one. */
    fun isSetupNeeded(error: ContainerError?): Boolean = error == ContainerError.NOT_FOUND
}

private fun <T> DaemonResult<T>.errorOrNull(): ContainerError? = (this as? DaemonResult.Failed)?.error
