package org.lineageos.pcterminal.core.flatpak

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class StoreErrorsTest {
    @Test
    fun keepsTheLastStateOfEachLineWithoutColors() {
        val output = "Looking for matches…\r\n\u001B[1mInstalling\u001B[0m org.mozilla.firefox\r\n" +
            "Downloading  10%\rDownloading  55%\r\n" +
            "\u001B]0;flatpak\u0007error: Unable to load summary from remote flathub: Could not resolve host\r\n\r\n"

        assertEquals(
            "Looking for matches…\nInstalling org.mozilla.firefox\nDownloading  55%\n" +
                "error: Unable to load summary from remote flathub: Could not resolve host",
            StoreErrors.cleanTail(output),
        )
    }

    @Test
    fun keepsTheEndFromAWholeLine() {
        val output = (1..500).joinToString("\n") { "line $it of the output" }

        val tail = StoreErrors.cleanTail(output, maxChars = 100)

        assertTrue(tail.length <= 100)
        assertTrue(tail.endsWith("line 500 of the output"))
        assertTrue(tail.startsWith("line "))
    }

    @Test
    fun keepsTheLastCharactersOfOneLongLine() {
        assertEquals("456789", StoreErrors.cleanTail("0123456789", maxChars = 6))
    }

    @Test
    fun savesTheEntryAsRootWithTheTextQuoted() {
        val task = StoreErrors.save("Install Firefox failed (exit 1)", "it's gone; \$(rm -rf /)")

        assertTrue(task.isRoot)
        assertTrue(task.script.contains("'Install Firefox failed (exit 1)'"))
        assertTrue(task.script.contains("'it'\\''s gone; \$(rm -rf /)'"))
        assertTrue(task.script.contains(StoreErrors.LOG))
        assertFalse(task.script.contains("it's"))
    }
}
