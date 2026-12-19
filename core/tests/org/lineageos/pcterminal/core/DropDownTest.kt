package org.lineageos.pcterminal.core

import org.junit.Assert.assertEquals
import org.junit.Test

class DropDownTest {
    @Test
    fun takesTheTopHalfAboveTheTaskbar() {
        assertEquals(Edges(0, 0, 1920, 612), placeDropDown(Edges(0, 0, 1920, 1280), Edges(0, 0, 0, 56), 50))
    }

    @Test
    fun staysInsideTheInsets() {
        assertEquals(Edges(10, 40, 1910, 660), placeDropDown(Edges(0, 0, 1920, 1280), Edges(10, 40, 10, 0), 50))
    }

    @Test
    fun hidesTheWindowThatWasAlreadyOnTop() {
        assertEquals(DropDownMove.HIDE, chooseDropDownMove(TopSpan(sinceMs = 1_000), nowMs = 5_000))
    }

    @Test
    fun hidesTheWindowPausedToReceiveTheKey() {
        assertEquals(DropDownMove.HIDE, chooseDropDownMove(TopSpan(sinceMs = 1_000, untilMs = 4_999), nowMs = 5_000))
    }

    @Test
    fun showsTheWindowThatWasNeverOnTop() {
        assertEquals(DropDownMove.SHOW, chooseDropDownMove(null, nowMs = 5_000))
    }

    @Test
    fun showsTheWindowThatLostTheTopEarlier() {
        assertEquals(DropDownMove.SHOW, chooseDropDownMove(TopSpan(sinceMs = 1_000, untilMs = 3_000), nowMs = 5_000))
    }

    @Test
    fun showsTheWindowThatTheKeysOwnLaunchJustRaised() {
        assertEquals(DropDownMove.SHOW, chooseDropDownMove(TopSpan(sinceMs = 4_800), nowMs = 5_000))
    }

    @Test
    fun showsTheWindowRaisedAndPausedByTheKey() {
        assertEquals(DropDownMove.SHOW, chooseDropDownMove(TopSpan(sinceMs = 4_990, untilMs = 4_999), nowMs = 5_000))
    }

    @Test
    fun followsTheDisplayOriginAndHeight() {
        assertEquals(Edges(100, 50, 1100, 250), placeDropDown(Edges(100, 50, 1100, 850), Edges(0, 0, 0, 0), 25))
    }
}
