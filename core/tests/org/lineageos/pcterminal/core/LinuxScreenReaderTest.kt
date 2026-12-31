package org.lineageos.pcterminal.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class LinuxScreenReaderTest {
    private val off = Features(
        isGamepads = true,
        isKvm = true,
        isVpnFollowed = true,
        isScreenReader = false,
        isKvmAvailable = true,
        gamepadNodes = 0,
    )
    private val on = off.copy(isScreenReader = true)

    @Test
    fun turnsTheSwitchOnWhenAndroidsReaderIsOnAndThePersonNeverSetIt() {
        assertEquals(FeaturesUpdate(isScreenReader = true), LinuxScreenReader.buildFollowUpdate(isAndroidReaderOn = true, hasChosen = false, features = off))
    }

    @Test
    fun leavesTheSwitchToThePersonOtherwise() {
        assertNull(LinuxScreenReader.buildFollowUpdate(isAndroidReaderOn = false, hasChosen = false, features = off))
        assertNull(LinuxScreenReader.buildFollowUpdate(isAndroidReaderOn = true, hasChosen = true, features = off))
        assertNull(LinuxScreenReader.buildFollowUpdate(isAndroidReaderOn = true, hasChosen = false, features = on))
        // The daemon did not answer: nothing is known, nothing is sent.
        assertNull(LinuxScreenReader.buildFollowUpdate(isAndroidReaderOn = true, hasChosen = false, features = null))
    }

    @Test
    fun aSwitchAlreadyOnCountsAsChosen() {
        assertTrue(LinuxScreenReader.isSettled(hasChosen = false, features = on))
        assertTrue(LinuxScreenReader.isSettled(hasChosen = true, features = off))
        assertFalse(LinuxScreenReader.isSettled(hasChosen = false, features = off))
        assertFalse(LinuxScreenReader.isSettled(hasChosen = false, features = null))
    }
}
