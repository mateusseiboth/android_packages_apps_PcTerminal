package org.lineageos.pcterminal.ui

import android.text.InputType
import android.view.KeyEvent
import android.view.View
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.EditorInfo
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusEventModifierNode
import androidx.compose.ui.focus.FocusState
import androidx.compose.ui.node.ModifierNodeElement
import androidx.compose.ui.platform.PlatformTextInputModifierNode
import androidx.compose.ui.platform.establishTextInputSession
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.launch
import org.lineageos.pcterminal.core.TerminalSession
import org.lineageos.pcterminal.core.terminal.KeyModifiers
import org.lineageos.pcterminal.core.terminal.TerminalKey

/** Asks for the on-screen keyboard again, after the person closed it: every touch of the terminal does. */
class SoftKeyboard {
    internal val requests = Channel<Unit>(Channel.CONFLATED)

    fun show() {
        requests.trySend(Unit)
    }
}

/**
 * The terminal as a text input for the on-screen keyboard (a tablet without its keyboard): while it has the
 * focus it holds an input session, so Android shows the keyboard when no hardware one is attached. What the
 * keyboard types goes to [session] like the hardware keys, through [keys].
 */
fun Modifier.softKeyboardInput(keyboard: SoftKeyboard, session: TerminalSession, keys: KeyHandler, onTyped: () -> Unit): Modifier =
    this then SoftKeyboardElement(keyboard, session, keys, onTyped)

private data class SoftKeyboardElement(
    val keyboard: SoftKeyboard,
    val session: TerminalSession,
    val keys: KeyHandler,
    val onTyped: () -> Unit,
) : ModifierNodeElement<SoftKeyboardNode>() {
    override fun create() = SoftKeyboardNode(keyboard, session, keys, onTyped)

    override fun update(node: SoftKeyboardNode) {
        node.keyboard = keyboard
        node.session = session
        node.keys = keys
        node.onTyped = onTyped
    }
}

private class SoftKeyboardNode(
    var keyboard: SoftKeyboard,
    var session: TerminalSession,
    var keys: KeyHandler,
    var onTyped: () -> Unit,
) : Modifier.Node(), PlatformTextInputModifierNode, FocusEventModifierNode {
    private var isFocused = false
    private var input: Job? = null

    override fun onAttach() {
        coroutineScope.launch {
            for (request in keyboard.requests) if (isFocused) startInput()
        }
    }

    override fun onFocusEvent(focusState: FocusState) {
        if (focusState.isFocused == isFocused) return
        isFocused = focusState.isFocused
        if (isFocused) startInput() else stopInput()
    }

    private fun startInput() {
        input?.cancel()
        input = coroutineScope.launch {
            establishTextInputSession {
                startInputMethod { attributes -> TerminalInputConnection(view, attributes, this@SoftKeyboardNode) }
            }
        }
    }

    private fun stopInput() {
        input?.cancel()
        input = null
    }

    fun type(text: CharSequence) {
        text.split('\n').forEachIndexed { i, line ->
            if (i > 0) session.sendKey(TerminalKey.ENTER, NO_MODIFIERS)
            if (line.isNotEmpty()) session.sendText(line)
        }
        onTyped()
    }

    fun press(event: KeyEvent) {
        if (event.action != KeyEvent.ACTION_DOWN) return
        keys.onKeyDown(event, session)
        onTyped()
    }

    fun erase(count: Int) {
        repeat(count) { session.sendKey(TerminalKey.BACKSPACE, NO_MODIFIERS) }
        onTyped()
    }
}

private val NO_MODIFIERS = KeyModifiers()

/**
 * No text to edit: a terminal has no field the keyboard could read back, so no suggestions, no autocorrect,
 * no full-screen editor. Keyboards then send keys or commit what was typed right away.
 */
private class TerminalInputConnection(view: View, attributes: EditorInfo, private val node: SoftKeyboardNode) :
    BaseInputConnection(view, false) {
    private var composing = ""

    init {
        attributes.inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD or
            InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
        attributes.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN or EditorInfo.IME_FLAG_NO_EXTRACT_UI or
            EditorInfo.IME_ACTION_NONE
    }

    /** The committed text replaces what was being composed. */
    override fun commitText(text: CharSequence, newCursorPosition: Int): Boolean {
        composing = ""
        node.type(text)
        return true
    }

    override fun sendKeyEvent(event: KeyEvent): Boolean {
        node.press(event)
        return true
    }

    override fun deleteSurroundingText(beforeLength: Int, afterLength: Int): Boolean {
        node.erase(beforeLength)
        return true
    }

    /** Some keyboards compose a word before committing it: what they compose is typed when they finish. */
    override fun setComposingText(text: CharSequence, newCursorPosition: Int): Boolean {
        composing = text.toString()
        return true
    }

    override fun finishComposingText(): Boolean {
        composing.takeIf { it.isNotEmpty() }?.let(node::type)
        composing = ""
        return true
    }
}
