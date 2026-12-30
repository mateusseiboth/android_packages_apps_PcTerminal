package org.lineageos.pcterminal.core.flatpak

/**
 * What a failed store task printed, for the person and for bug reports (#735): [cleanTail] turns the end of the pty's
 * output into plain lines (no colors, a progress line only in its last state), and [save] writes it into the
 * container's [LOG], which pc-containerd's `base_logs` hands to Diagnostics (PROTOCOL.md).
 */
object StoreErrors {
    const val LOG = "/var/tmp/pc-store.log"
    const val MAX_CHARS = 4096

    /** What the log keeps of earlier failures before a new one, so it stays small. */
    private const val KEPT_BYTES = 12288

    // CSI (colors, cursor moves), OSC (window titles) and the two-byte escapes.
    private val ESCAPES = Regex("\\x1B\\[[0-?]*[ -/]*[@-~]|\\x1B\\][^\\x07\\x1B]*(\\x07|\\x1B\\\\)|\\x1B[@-Z\\\\-_]")
    private val CONTROLS = Regex("[\\x00-\\x08\\x0B\\x0C\\x0E-\\x1F\\x7F]")

    /** The last [maxChars] of [output] as plain text, from its first whole line when it was cut. */
    fun cleanTail(output: String, maxChars: Int = MAX_CHARS): String {
        val text = output.replace(ESCAPES, "").split('\n')
            .map { it.trimEnd('\r').substringAfterLast('\r').replace(CONTROLS, "") }
            .joinToString("\n").trimEnd()
        if (text.length <= maxChars) return text
        val cut = text.takeLast(maxChars)
        val lineEnd = cut.indexOf('\n')
        return cut.takeIf { lineEnd < 0 || lineEnd == cut.length - 1 } ?: cut.substring(lineEnd + 1)
    }

    /**
     * Adds [title] and [text] to [LOG], as root so the file always has the same owner, keeping only the end of what
     * was there. A new file replaces the old one, so a link left at its place is never written through.
     */
    fun save(title: String, text: String): FlatpakTask = FlatpakTask(
        """
        f=$LOG; t=${'$'}(mktemp /var/tmp/pc-store.XXXXXX) || exit 1
        { [ -f "${'$'}f" ] && [ ! -L "${'$'}f" ] && tail -c $KEPT_BYTES "${'$'}f"; printf '\n--- %s %s ---\n' "${'$'}(date '+%F %T')" ${quote(title)}; printf '%s\n' ${quote(text)}; } > "${'$'}t" &&
            chmod 644 "${'$'}t" && mv -f "${'$'}t" "${'$'}f"
        """.trimIndent(),
        isRoot = true,
    )

    private fun quote(value: String): String = "'" + value.replace("'", "'\\''") + "'"
}
