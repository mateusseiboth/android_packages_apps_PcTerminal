package org.lineageos.pcterminal

import android.app.Activity
import android.app.ActivityManager
import android.app.TaskLocation
import android.content.Context
import android.content.Intent
import android.graphics.Rect
import android.hardware.input.AppLaunchData
import android.hardware.input.InputGestureData
import android.hardware.input.InputManager
import android.os.OutcomeReceiver
import android.os.SystemClock
import android.util.Log
import android.view.KeyEvent
import android.view.WindowInsets
import org.lineageos.pcterminal.core.DropDownMove
import org.lineageos.pcterminal.core.Edges
import org.lineageos.pcterminal.core.TopSpan
import org.lineageos.pcterminal.core.chooseDropDownMove
import org.lineageos.pcterminal.core.placeDropDown

private const val TAG = "PcTerminal"
private const val PREFS = "drop_down"
private const val KEY_REGISTERED = "key_registered"
private const val HEIGHT_PERCENT = 50

/** F12 alone, then Meta+F12 when the system keeps F12 for itself. */
private val KEY_MODIFIERS = listOf(0, KeyEvent.META_META_ON)

/**
 * Whether the gesture is ours after addCustomInputGesture: added now, or, when the trigger is taken, by an earlier
 * start. ERROR_ALREADY_EXISTS only says some gesture has the key, maybe one the person set up.
 */
private val GESTURE_CHECKS: Map<Int, (InputManager, InputGestureData) -> Boolean> = mapOf(
    InputManager.CUSTOM_INPUT_GESTURE_RESULT_SUCCESS to { _, _ -> true },
    InputManager.CUSTOM_INPUT_GESTURE_RESULT_ERROR_ALREADY_EXISTS to { input, gesture -> isGestureOurs(input, gesture) },
)

private fun isGestureOurs(input: InputManager, gesture: InputGestureData): Boolean =
    runCatching { input.getCustomInputGestures(null).any { it == gesture } }
        .onFailure { Log.w(TAG, "custom gestures not read", it) }
        .getOrDefault(false)

/**
 * The drop-down mode (README, "The app"): F12 brings the window down along the top of the display and sends it
 * back, as Yakuake does. The key is a custom input gesture, registered once, that starts RunActivity with
 * ACTION_MAIN; MainActivity takes that as the toggle (runRequested only takes ACTION_RUN).
 */
object DropDown {
    /** Before the first show: the window of a new activity is not up yet. */
    const val FIRST_SHOW_DELAY_MS = 400L

    /** Once the launch has brought the task to the front. */
    private const val SHOW_DELAY_MS = 80L

    /** Registers the key once, so a change the person makes in Android's keyboard shortcuts stays. */
    fun registerKey(context: Context) {
        val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        if (prefs.getBoolean(KEY_REGISTERED, false)) return
        val input = context.getSystemService(InputManager::class.java) ?: return
        val isRegistered = KEY_MODIFIERS.any { modifiers ->
            val gesture = buildGesture(context.packageName, modifiers)
            val result = runCatching { input.addCustomInputGesture(gesture) }
                .onFailure { Log.w(TAG, "drop-down key not registered", it) }
                .getOrNull()
            GESTURE_CHECKS[result]?.invoke(input, gesture) ?: false
        }
        if (isRegistered) prefs.edit().putBoolean(KEY_REGISTERED, true).apply()
    }

    private fun buildGesture(packageName: String, modifiers: Int): InputGestureData = InputGestureData.Builder()
        .setTrigger(InputGestureData.createKeyTrigger(KeyEvent.KEYCODE_F12, modifiers))
        .setAppLaunchData(AppLaunchData.ComponentData(packageName, MainActivity.RUN_ACTIVITY))
        .build()

    fun isToggle(intent: Intent?): Boolean =
        intent?.component?.className == MainActivity.RUN_ACTIVITY && intent.action == Intent.ACTION_MAIN

    /**
     * The activity's last span as the top resumed one (the focused task). Not window focus: a popup such as the
     * right button's menu takes that while the terminal is still the front task.
     */
    private var top: TopSpan? = null

    fun onTopChanged(isTop: Boolean) {
        val now = SystemClock.uptimeMillis()
        top = if (isTop) TopSpan(now) else top?.copy(untilMs = top?.untilMs ?: now)
    }

    private val MOVES: Map<DropDownMove, (Activity) -> Unit> = mapOf(
        DropDownMove.HIDE to { activity -> activity.moveTaskToBack(true) },
        DropDownMove.SHOW to { activity -> showLater(activity, SHOW_DELAY_MS) },
    )

    /** Sends the window back when it was already the front task, else brings it down ([chooseDropDownMove]). */
    fun toggle(activity: Activity) {
        MOVES.getValue(chooseDropDownMove(top, SystemClock.uptimeMillis()))(activity)
    }

    fun showLater(activity: Activity, delayMs: Long) {
        activity.window.decorView.postDelayed({ runCatching { show(activity) }.onFailure { Log.w(TAG, "drop-down", it) } }, delayMs)
    }

    private fun show(activity: Activity) {
        val metrics = activity.windowManager.maximumWindowMetrics
        val insets = metrics.windowInsets.getInsetsIgnoringVisibility(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
        val display = metrics.bounds
        val place = placeDropDown(
            Edges(display.left, display.top, display.right, display.bottom),
            Edges(insets.left, insets.top, insets.right, insets.bottom),
            HEIGHT_PERCENT,
        )
        val bounds = Rect(place.left, place.top, place.right, place.bottom)
        val task = activity.getSystemService(ActivityManager::class.java)?.appTasks
            ?.firstOrNull { it.taskInfo?.taskId == activity.taskId } ?: return
        task.moveTaskTo(TaskLocation(activity.display.displayId, bounds), activity.mainExecutor, object : OutcomeReceiver<TaskLocation, Exception> {
            override fun onResult(location: TaskLocation) = Unit

            override fun onError(error: Exception) {
                Log.w(TAG, "drop-down window not moved to $bounds", error)
            }
        })
    }
}
