package org.lineageos.pcterminal.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.width
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.input.pointer.PointerEvent
import androidx.compose.ui.input.pointer.PointerEventType
import androidx.compose.ui.input.pointer.isPrimaryPressed
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.dp
import kotlin.math.roundToInt

private val BAR_WIDTH = 12.dp
private val BAR_INSET = 2.dp
private val MIN_THUMB = 24.dp
private const val TRACK_ALPHA = 0.08f
private const val THUMB_ALPHA = 0.35f
private const val THUMB_ACTIVE_ALPHA = 0.65f
private const val WHEEL_LINES = 3

/**
 * Where the thumb sits for a view of [rows] lines that is [offset] lines above the bottom of a history of
 * [scrollback] lines, on a track [track] pixels tall. The thumb's length is the visible share of all lines.
 */
class ScrollbarGeometry(private val rows: Int, private val scrollback: Int, private val offset: Int, private val track: Float, minThumb: Float) {
    val thumbHeight = (track * rows / (rows + scrollback)).coerceIn(minOf(minThumb, track), track)
    private val travel = track - thumbHeight
    val thumbTop = travel * (1f - offset.toFloat() / scrollback.coerceAtLeast(1))

    /** The scroll offset that puts the thumb's top at [top]. */
    fun findOffset(top: Float): Int {
        if (travel <= 0f) return 0
        return ((1f - top.coerceIn(0f, travel) / travel) * scrollback).roundToInt()
    }

    fun isOnThumb(y: Float): Boolean = y >= thumbTop && y <= thumbTop + thumbHeight
}

/**
 * A vertical scroll bar over the right edge of the terminal: the thumb shows where the view is in the
 * history, can be dragged, and a click on the track above or below it scrolls a page. Only shown while there
 * is history to scroll (never on the alternate screen, which has none). [version] makes it follow the output.
 */
@Composable
fun TerminalScrollbar(state: TerminalViewState, version: Long, modifier: Modifier = Modifier) {
    version.let { }
    val session = state.session
    if (session.isAlternateScreen || session.scrollbackSize <= 0) return
    val density = LocalDensity.current
    val color = MaterialTheme.colorScheme.onSurface
    var height by remember { mutableFloatStateOf(0f) }
    var isActive by remember { mutableStateOf(false) }
    val geometry = ScrollbarGeometry(session.rows, session.scrollbackSize, state.scrollOffset, height, with(density) { MIN_THUMB.toPx() })
    Box(
        modifier
            .fillMaxHeight()
            .width(BAR_WIDTH)
            .onSizeChanged { height = it.height.toFloat() }
            .pointerInput(state) {
                var grab = 0f
                awaitPointerEventScope {
                    while (true) {
                        val event = awaitPointerEvent()
                        val change = event.changes.firstOrNull() ?: continue
                        val current = ScrollbarGeometry(session.rows, session.scrollbackSize, state.scrollOffset, size.height.toFloat(), MIN_THUMB.toPx())
                        if (event.type == PointerEventType.Scroll) {
                            state.scrollBy(-(change.scrollDelta.y * WHEEL_LINES).roundToInt())
                            change.consume()
                            continue
                        }
                        if (event.type == PointerEventType.Press && isPrimary(event)) {
                            val onThumb = current.isOnThumb(change.position.y)
                            grab = if (onThumb) change.position.y - current.thumbTop else current.thumbHeight / 2
                            isActive = true
                            if (!onThumb) state.scrollBy(if (change.position.y < current.thumbTop) session.rows else -session.rows)
                        }
                        if (isActive && event.type == PointerEventType.Move && isPrimary(event)) {
                            state.scrollTo(current.findOffset(change.position.y - grab))
                        }
                        if (event.type == PointerEventType.Release || !isPrimary(event)) isActive = false
                        change.consume()
                    }
                }
            },
    ) {
        Canvas(Modifier.matchParentSize()) {
            val inset = BAR_INSET.toPx()
            val radius = CornerRadius((size.width - 2 * inset) / 2)
            val bar = Size(size.width - 2 * inset, size.height)
            drawRoundRect(color.copy(alpha = TRACK_ALPHA), Offset(inset, 0f), bar, radius)
            val alpha = if (isActive) THUMB_ACTIVE_ALPHA else THUMB_ALPHA
            drawRoundRect(color.copy(alpha = alpha), Offset(inset, geometry.thumbTop), Size(bar.width, geometry.thumbHeight), radius)
        }
    }
}

private fun isPrimary(event: PointerEvent): Boolean = event.buttons.isPrimaryPressed
