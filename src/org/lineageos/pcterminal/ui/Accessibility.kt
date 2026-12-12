package org.lineageos.pcterminal.ui

import android.content.Context
import android.view.View
import android.view.accessibility.AccessibilityManager
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.text
import androidx.compose.ui.semantics.textSelectionRange
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.TextRange
import kotlinx.coroutines.delay
import org.lineageos.pcterminal.R
import org.lineageos.pcterminal.TerminalTab
import org.lineageos.pcterminal.core.terminal.ScreenAnnouncer
import org.lineageos.pcterminal.core.terminal.ScreenText

/** How long the output must stay quiet before the new lines are read out. */
private const val OUTPUT_QUIET_MS = 150L

/**
 * True while a screen reader (TalkBack, BackTalk) is on. Touch exploration, not "any service": a key mapper or
 * another accessibility service that reads nothing aloud must not make the terminal diff every screen.
 */
@Composable
fun rememberIsAccessibilityEnabled(): Boolean {
    val manager = LocalContext.current.getSystemService(Context.ACCESSIBILITY_SERVICE) as AccessibilityManager
    var enabled by remember(manager) { mutableStateOf(manager.isTouchExplorationEnabled) }
    DisposableEffect(manager) {
        val listener = AccessibilityManager.TouchExplorationStateChangeListener { enabled = it }
        manager.addTouchExplorationStateChangeListener(listener)
        enabled = manager.isTouchExplorationEnabled
        onDispose { manager.removeTouchExplorationStateChangeListener(listener) }
    }
    return enabled
}

/**
 * The terminal's text for a screen reader: the screen as lines, with the cursor as the text selection. The
 * text is built when the reader asks; [version] is read so the node refreshes with every change.
 */
@Composable
fun Modifier.terminalSemantics(tab: TerminalTab, version: Long, scrollOffset: Int): Modifier {
    val label = stringResource(R.string.terminal_view_label)
    return semantics {
        version.let { }
        val screen = ScreenText.of(tab.session.snapshot(scrollOffset))
        contentDescription = label
        text = AnnotatedString(screen.text)
        textSelectionRange = TextRange(screen.cursor)
    }
}

/**
 * Says what the person types as they type it, and the new output once it pauses. Nothing is computed while no
 * screen reader is on.
 */
@Composable
fun TerminalAnnouncements(tab: TerminalTab, version: Long, enabled: Boolean) {
    val view = LocalView.current
    val space = stringResource(R.string.terminal_space)
    val announcer = remember(tab, enabled) { ScreenAnnouncer() }
    LaunchedEffect(announcer, version) {
        if (!enabled) return@LaunchedEffect
        announcer.onChange(tab.session.snapshot())?.let { view.announce(it.ifBlank { space }) }
        // A newer change cancels this wait, so the lines are read once the output pauses.
        delay(OUTPUT_QUIET_MS)
        announcer.takePending()?.let(view::announce)
    }
}

@Suppress("DEPRECATION")
private fun View.announce(text: String) = announceForAccessibility(text)
