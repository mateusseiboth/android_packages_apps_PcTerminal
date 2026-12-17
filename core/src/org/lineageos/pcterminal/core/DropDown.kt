package org.lineageos.pcterminal.core

/** A rectangle in pixels, by its edges as android.graphics.Rect has them. */
data class Edges(val left: Int, val top: Int, val right: Int, val bottom: Int)

/**
 * Where the drop-down window goes (README, "The app"): along the top of [display], inside its [insets] (the
 * taskbar, the status bar), the whole width between them and [percent] of the height between them.
 */
fun placeDropDown(display: Edges, insets: Edges, percent: Int): Edges {
    val top = display.top + insets.top
    val height = (display.bottom - insets.bottom - top) * percent / 100
    return Edges(display.left + insets.left, top, display.right - insets.right, top + height)
}

/** What F12 does to the drop-down window. */
enum class DropDownMove { SHOW, HIDE }

/**
 * The last time the window was the top resumed activity (the focused task): since [sinceMs], until [untilMs], null
 * while it still is.
 */
data class TopSpan(val sinceMs: Long, val untilMs: Long? = null)

/**
 * How long after the window became the top one F12's own launch is taken to have raised it. The launch that
 * delivers F12 brings the task forward too, and the system can report that just before or just after the key.
 */
const val RAISED_BY_KEY_MS = 500L

/**
 * How long before the key a lost top state still counts: Android pauses the activity to deliver the new intent, so
 * the window stops being the top one just before onNewIntent and is the top one again right after.
 */
const val PAUSED_FOR_KEY_MS = 100L

/**
 * F12 sends the window back only when it was the top one before this press, for [RAISED_BY_KEY_MS] or more; a window
 * behind others, hidden, or just raised by the key comes down instead.
 */
fun chooseDropDownMove(top: TopSpan?, nowMs: Long): DropDownMove {
    val until = top?.untilMs
    val isTopAtKey = top != null && (until == null || nowMs - until <= PAUSED_FOR_KEY_MS)
    val isTopBefore = top != null && (until ?: nowMs) - top.sinceMs >= RAISED_BY_KEY_MS
    return if (isTopAtKey && isTopBefore) DropDownMove.HIDE else DropDownMove.SHOW
}
