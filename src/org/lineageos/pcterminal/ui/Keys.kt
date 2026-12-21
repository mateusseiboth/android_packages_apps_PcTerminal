package org.lineageos.pcterminal.ui

import android.view.KeyCharacterMap
import android.view.KeyEvent
import org.lineageos.pcterminal.core.TerminalSession
import org.lineageos.pcterminal.core.terminal.KeyModifiers
import org.lineageos.pcterminal.core.terminal.TerminalKey

/** Window actions on Ctrl+Shift and Ctrl+PageUp/PageDown, as other terminals have them. */
enum class Shortcut { COPY, PASTE, SELECT_ALL, NEW_TAB, CLOSE_TAB, NEXT_TAB, PREVIOUS_TAB, SCROLL_UP, SCROLL_DOWN }

private val CTRL_SHIFT_SHORTCUTS = mapOf(
    KeyEvent.KEYCODE_C to Shortcut.COPY,
    KeyEvent.KEYCODE_V to Shortcut.PASTE,
    KeyEvent.KEYCODE_A to Shortcut.SELECT_ALL,
    KeyEvent.KEYCODE_T to Shortcut.NEW_TAB,
    KeyEvent.KEYCODE_W to Shortcut.CLOSE_TAB,
)

private val CTRL_SHORTCUTS = mapOf(
    KeyEvent.KEYCODE_PAGE_DOWN to Shortcut.NEXT_TAB,
    KeyEvent.KEYCODE_PAGE_UP to Shortcut.PREVIOUS_TAB,
    KeyEvent.KEYCODE_TAB to Shortcut.NEXT_TAB,
)

private val SHIFT_SHORTCUTS = mapOf(
    KeyEvent.KEYCODE_PAGE_UP to Shortcut.SCROLL_UP,
    KeyEvent.KEYCODE_PAGE_DOWN to Shortcut.SCROLL_DOWN,
)

/** Shift+Left and Shift+Right switch tabs as in Yakuake, only when turned on in Settings: off, programs get them. */
private val SHIFT_TAB_SHORTCUTS = mapOf(
    KeyEvent.KEYCODE_DPAD_LEFT to Shortcut.PREVIOUS_TAB,
    KeyEvent.KEYCODE_DPAD_RIGHT to Shortcut.NEXT_TAB,
)

/** Shortcut tables by (ctrl, shift). */
private val SHORTCUTS = mapOf(
    (true to true) to CTRL_SHIFT_SHORTCUTS,
    (true to false) to CTRL_SHORTCUTS,
    (false to true) to SHIFT_SHORTCUTS,
)

private val SPECIAL_KEYS = mapOf(
    KeyEvent.KEYCODE_DPAD_UP to TerminalKey.UP,
    KeyEvent.KEYCODE_DPAD_DOWN to TerminalKey.DOWN,
    KeyEvent.KEYCODE_DPAD_LEFT to TerminalKey.LEFT,
    KeyEvent.KEYCODE_DPAD_RIGHT to TerminalKey.RIGHT,
    KeyEvent.KEYCODE_MOVE_HOME to TerminalKey.HOME,
    KeyEvent.KEYCODE_MOVE_END to TerminalKey.END,
    KeyEvent.KEYCODE_PAGE_UP to TerminalKey.PAGE_UP,
    KeyEvent.KEYCODE_PAGE_DOWN to TerminalKey.PAGE_DOWN,
    KeyEvent.KEYCODE_INSERT to TerminalKey.INSERT,
    KeyEvent.KEYCODE_FORWARD_DEL to TerminalKey.DELETE,
    KeyEvent.KEYCODE_DEL to TerminalKey.BACKSPACE,
    KeyEvent.KEYCODE_TAB to TerminalKey.TAB,
    KeyEvent.KEYCODE_ENTER to TerminalKey.ENTER,
    KeyEvent.KEYCODE_NUMPAD_ENTER to TerminalKey.ENTER,
    KeyEvent.KEYCODE_ESCAPE to TerminalKey.ESCAPE,
    KeyEvent.KEYCODE_F1 to TerminalKey.F1,
    KeyEvent.KEYCODE_F2 to TerminalKey.F2,
    KeyEvent.KEYCODE_F3 to TerminalKey.F3,
    KeyEvent.KEYCODE_F4 to TerminalKey.F4,
    KeyEvent.KEYCODE_F5 to TerminalKey.F5,
    KeyEvent.KEYCODE_F6 to TerminalKey.F6,
    KeyEvent.KEYCODE_F7 to TerminalKey.F7,
    KeyEvent.KEYCODE_F8 to TerminalKey.F8,
    KeyEvent.KEYCODE_F9 to TerminalKey.F9,
    KeyEvent.KEYCODE_F10 to TerminalKey.F10,
    KeyEvent.KEYCODE_F11 to TerminalKey.F11,
    KeyEvent.KEYCODE_F12 to TerminalKey.F12,
)

/**
 * Hardware keys of one terminal: shortcuts, then special keys, then typed characters with dead keys.
 * [isShiftArrowsSwitchingTabs] says whether Shift+Left and Shift+Right are tab shortcuts.
 */
class KeyHandler(private val isShiftArrowsSwitchingTabs: () -> Boolean, private val onShortcut: (Shortcut) -> Unit) {
    private var deadAccent = 0
    // Keys whose press was taken before the input method: their release is taken too, so it never reaches it alone.
    private val takenBeforeIme = mutableSetOf<Int>()

    /**
     * Ctrl and Alt combinations, before the input method sees them (#468). A keyboard app that types a non-Latin
     * language from the hardware keys (Gboard in Russian) turns Ctrl+U into the text "г": the terminal takes the
     * combination from the key itself instead, as on any layout. Ctrl+Space stays with Android, which switches
     * the language with it. True when the key was used.
     */
    fun onKeyBeforeIme(event: KeyEvent, session: TerminalSession): Boolean {
        if (event.action == KeyEvent.ACTION_UP) return takenBeforeIme.remove(event.keyCode)
        if (event.action != KeyEvent.ACTION_DOWN || !isCombination(event)) return false
        val isUsed = onKeyDown(event, session)
        if (isUsed) takenBeforeIme.add(event.keyCode)
        return isUsed
    }

    /** True when the key was used. */
    fun onKeyDown(event: KeyEvent, session: TerminalSession): Boolean {
        // Alt is the left one: the right one is AltGr, which types characters (/ and ? on Brazilian keyboards).
        val modifiers = KeyModifiers(shift = event.isShiftPressed, alt = event.isLeftAltPressed(), ctrl = event.isCtrlPressed)
        findShortcut(event, modifiers)?.let {
            onShortcut(it)
            return true
        }
        SPECIAL_KEYS[event.keyCode]?.let {
            session.sendKey(it, modifiers)
            return true
        }
        return sendCharacter(event, modifiers, session)
    }

    private fun findShortcut(event: KeyEvent, m: KeyModifiers): Shortcut? {
        if (m.alt) return null
        SHORTCUTS[m.ctrl to m.shift]?.get(event.keyCode)?.let { return it }
        return SHIFT_TAB_SHORTCUTS[event.keyCode]?.takeIf { m.shift && !m.ctrl && isShiftArrowsSwitchingTabs() }
    }

    private fun sendCharacter(event: KeyEvent, modifiers: KeyModifiers, session: TerminalSession): Boolean {
        val meta = event.metaState and (KeyEvent.META_CTRL_MASK or KeyEvent.META_ALT_LEFT_ON).inv()
        val unicode = characterOf(event, meta, modifiers)
        if (unicode == 0) return false
        if (unicode and KeyCharacterMap.COMBINING_ACCENT != 0) {
            deadAccent = unicode and KeyCharacterMap.COMBINING_ACCENT_MASK
            return true
        }
        val composed = deadAccent.takeIf { it != 0 }?.let { KeyCharacterMap.getDeadChar(it, unicode) }?.takeIf { it != 0 } ?: unicode
        deadAccent = 0
        session.sendText(String(Character.toChars(composed)), modifiers)
        return true
    }

    /**
     * What the key types. With Ctrl or Alt held, a key that types a non-Latin character in the person's layout
     * (Russian, Greek, Arabic) gives the Latin one of the same key, as other terminals do: Ctrl+U is Ctrl-U in
     * every layout.
     */
    private fun characterOf(event: KeyEvent, meta: Int, modifiers: KeyModifiers): Int {
        val unicode = event.getUnicodeChar(meta)
        if (!(modifiers.ctrl || modifiers.alt) || unicode in ASCII) return unicode
        return LATIN_KEYS.get(event.keyCode, meta).takeIf { it in ASCII } ?: unicode
    }
}

private val ASCII = 1..0x7F

/** Android's built-in US layout: the Latin character of each key. */
private val LATIN_KEYS: KeyCharacterMap by lazy { KeyCharacterMap.load(KeyCharacterMap.VIRTUAL_KEYBOARD) }

/** Ctrl or the left Alt held, other than Ctrl+Space (Android's language switch) and the modifier keys themselves. */
private fun isCombination(event: KeyEvent): Boolean {
    if (KeyEvent.isModifierKey(event.keyCode)) return false
    if (!event.isCtrlPressed && !event.isLeftAltPressed()) return false
    return !(event.keyCode == KeyEvent.KEYCODE_SPACE && !event.isLeftAltPressed())
}

private fun KeyEvent.isLeftAltPressed(): Boolean = metaState and KeyEvent.META_ALT_LEFT_ON != 0
