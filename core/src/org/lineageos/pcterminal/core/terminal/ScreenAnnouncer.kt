package org.lineageos.pcterminal.core.terminal

/** The screen as plain text for a screen reader, with the cursor as an index into it. */
data class ScreenText(val text: String, val cursor: Int) {
    companion object {
        /** Lines end where their text ends; the cursor line is padded so the cursor always points inside the text. */
        fun of(snapshot: TerminalSnapshot): ScreenText {
            val lines = snapshot.lines.map { it.text.trimEnd() }.toMutableList()
            val last = maxOf(lines.indexOfLast { it.isNotEmpty() }, snapshot.cursorRow).coerceIn(0, lines.lastIndex.coerceAtLeast(0))
            val shown = lines.take(last + 1).toMutableList()
            val row = snapshot.cursorRow.coerceIn(0, shown.lastIndex.coerceAtLeast(0))
            if (shown.isNotEmpty()) shown[row] = shown[row].padEnd(snapshot.cursorCol)
            val before = shown.take(row).sumOf { it.length + 1 }
            return ScreenText(shown.joinToString("\n"), before + snapshot.cursorCol)
        }
    }
}

/**
 * Decides what a screen reader should say as the screen changes. [onChange] answers at once for what the
 * person is typing or moving over (the echoed characters, the character the cursor passed) and keeps the
 * other new lines for [takePending], which the caller asks for once the output has paused. Only lines that
 * changed are said, never the whole screen.
 */
class ScreenAnnouncer {
    private var previous: Screen? = null
    private val pending = sortedMapOf<Long, String>()

    private class Screen(val snapshot: TerminalSnapshot) {
        val lines: Map<Long, String> = snapshot.lines.withIndex()
            .associate { (row, line) -> snapshot.topLineNumber + row to line.text.trimEnd() }
        val cursorLine: Long = snapshot.topLineNumber + snapshot.cursorRow
        val cursorCol: Int = snapshot.cursorCol

        fun isSameLayout(other: Screen) =
            snapshot.rows == other.snapshot.rows && snapshot.cols == other.snapshot.cols &&
                snapshot.isAlternateScreen == other.snapshot.isAlternateScreen
    }

    /** What to say right now for this new state of the screen, or null. */
    fun onChange(snapshot: TerminalSnapshot): String? {
        val now = Screen(snapshot)
        val before = previous
        previous = now
        if (before == null || !before.isSameLayout(now)) {
            pending.clear()
            return null
        }
        val changed = now.lines.filter { (number, text) -> before.lines[number] != text }
        if (changed.isEmpty()) return sayCursorMove(before, now)
        return sayEcho(before, now, changed) ?: null.also { keepPending(now, changed) }
    }

    /** The new lines kept since the last call, newest [MAX_LINES] at most, or null when there are none. */
    fun takePending(): String? {
        val text = pending.values.toList().takeLast(MAX_LINES).joinToString("\n")
        pending.clear()
        return text.ifBlank { null }
    }

    private fun keepPending(now: Screen, changed: Map<Long, String>) {
        if (now.snapshot.isAlternateScreen) return
        changed.filterValues { it.isNotBlank() }.forEach { (number, text) -> pending[number] = text }
    }

    private fun sayEcho(before: Screen, now: Screen, changed: Map<Long, String>): String? {
        val (number, text) = changed.entries.singleOrNull() ?: return null
        if (number != now.cursorLine) return null
        return findEdit(before.lines[number].orEmpty(), text)
    }

    /** The characters typed or erased in [old] to make [new], when it is a short insertion or deletion. */
    private fun findEdit(old: String, new: String): String? {
        val prefix = old.commonPrefixWith(new).length
        val suffix = old.drop(prefix).commonSuffixWith(new.drop(prefix)).length
        val removed = old.substring(prefix, old.length - suffix)
        val added = new.substring(prefix, new.length - suffix)
        return when {
            removed.isEmpty() && added.length in 1..MAX_ECHO -> added
            added.isEmpty() && removed.length in 1..MAX_ECHO -> removed
            else -> null
        }
    }

    /** No text changed: the characters the cursor passed over on its line, or the line it moved to. */
    private fun sayCursorMove(before: Screen, now: Screen): String? {
        if (!now.snapshot.isCursorVisible) return null
        if (before.cursorLine != now.cursorLine) return now.lines[now.cursorLine]?.ifBlank { null }
        val from = minOf(before.cursorCol, now.cursorCol)
        val to = maxOf(before.cursorCol, now.cursorCol)
        if (from == to || to - from > MAX_ECHO) return null
        return now.lines[now.cursorLine].orEmpty().padEnd(to).substring(from, to)
    }

    companion object {
        /** More characters than this at once are output, not typing. */
        const val MAX_ECHO = 8
        const val MAX_LINES = 40
    }
}
