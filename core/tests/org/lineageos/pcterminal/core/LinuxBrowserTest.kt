package org.lineageos.pcterminal.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class LinuxBrowserTest {
    private val chrome = DesktopApp(
        "google-chrome",
        "Google Chrome",
        listOf("/usr/bin/google-chrome-stable", "%U"),
        icon = "google-chrome",
        mimeTypes = listOf("text/html", "x-scheme-handler/http", "x-scheme-handler/https"),
        file = "/usr/share/applications/google-chrome.desktop",
    )

    @Test
    fun takesOnlyHttpAndHttpsLinks() {
        assertTrue(LinuxBrowser.isWebUrl("https://example.com/a?b=c"))
        assertTrue(LinuxBrowser.isWebUrl("HTTP://example.com"))
        assertFalse(LinuxBrowser.isWebUrl("file:///etc/passwd"))
        assertFalse(LinuxBrowser.isWebUrl("javascript:alert(1)"))
        assertFalse(LinuxBrowser.isWebUrl("intent://x#Intent;end"))
        assertFalse(LinuxBrowser.isWebUrl("--renderer-cmd-prefix=sh https://example.com"))
        assertFalse(LinuxBrowser.isWebUrl("https://"))
        assertFalse(LinuxBrowser.isWebUrl("https://example.com/a b"))
        assertFalse(LinuxBrowser.isWebUrl("https://example.com/\nrm"))
        assertFalse(LinuxBrowser.isWebUrl("https://example.com/" + "a".repeat(LinuxBrowser.MAX_URL_CHARS)))
    }

    @Test
    fun aLinkFromTheCompositorGoesBackToAndroid() {
        assertEquals(LinkRoute.ANDROID, LinuxBrowser.routeOf("https://example.com", LinuxBrowser.COMPOSITOR_PACKAGE))
        assertEquals(LinkRoute.LINUX, LinuxBrowser.routeOf("https://example.com", "com.google.android.gm"))
        assertEquals(LinkRoute.LINUX, LinuxBrowser.routeOf("https://example.com", null))
        assertEquals(LinkRoute.REFUSED, LinuxBrowser.routeOf("content://x/y", null))
        assertEquals(LinkRoute.REFUSED, LinuxBrowser.routeOf("content://x/y", LinuxBrowser.COMPOSITOR_PACKAGE))
    }

    @Test
    fun withoutABrowserXdgOpenTakesTheLinkAsOneArgument() {
        val url = "https://example.com/?q=\$(reboot);`id`"
        assertEquals(listOf("xdg-open", url), LinuxBrowser.commandOf(url, null))
    }

    @Test
    fun theLinkFillsTheUrlFieldCodes() {
        assertEquals(listOf("/usr/bin/google-chrome-stable", "https://a.b"), LinuxBrowser.commandOf("https://a.b", chrome))
        val firefox = DesktopApp("firefox", "Firefox", listOf("firefox", "--name=%c", "%u"))
        assertEquals(listOf("firefox", "--name=Firefox", "https://a.b"), LinuxBrowser.commandOf("https://a.b", firefox))
        val inWord = DesktopApp("x", "X", listOf("x", "--url=%u"))
        assertEquals(listOf("x", "--url=https://a.b"), LinuxBrowser.commandOf("https://a.b", inWord))
    }

    @Test
    fun otherFieldCodesGoAwayAndAPercentStays() {
        val app = DesktopApp("x", "X", listOf("x", "%k", "%i", "--p=100%%", "%%u", "%U"), icon = "x-icon")
        assertEquals(listOf("x", "--icon", "x-icon", "--p=100%", "%u", "https://a.b"), LinuxBrowser.commandOf("https://a.b", app))
        val noIcon = DesktopApp("x", "X", listOf("x", "%i", "%d", "%U"))
        assertEquals(listOf("x", "https://a.b"), LinuxBrowser.commandOf("https://a.b", noIcon))
    }

    @Test
    fun anExecWithoutAUrlCodeGetsTheLinkAtTheEnd() {
        val app = DesktopApp("x", "X", listOf("x", "--new-window"))
        assertEquals(listOf("x", "--new-window", "https://a.b"), LinuxBrowser.commandOf("https://a.b", app))
        // A literal %u (written %%u) is not a field code.
        val literal = DesktopApp("x", "X", listOf("x", "%%u"))
        assertEquals(listOf("x", "%u", "https://a.b"), LinuxBrowser.commandOf("https://a.b", literal))
    }

    @Test
    fun anEntryWithoutExecFallsBackToXdgOpen() {
        val broken = DesktopApp("x", "X", emptyList())
        assertEquals(listOf("xdg-open", "https://a.b"), LinuxBrowser.commandOf("https://a.b", broken))
    }

    @Test
    fun browsersAreTheHttpsHandlersButNotTheBundlesAndroidEntry() {
        val editor = DesktopApp("org.gnome.TextEditor", "Text Editor", listOf("gnome-text-editor", "%U"), mimeTypes = listOf("text/plain"))
        val android = DesktopApp(
            "android",
            "Android",
            listOf("/run/pc-x11/bin/xdg-open", "%u"),
            mimeTypes = listOf("x-scheme-handler/http", "x-scheme-handler/https"),
            file = "/run/pc-x11/share/applications/android.desktop",
        )
        assertEquals(listOf(chrome), LinuxBrowser.browsersOf(listOf(editor, chrome, android)))
    }

    @Test
    fun theChosenContainerOrTheFirstOne() {
        assertEquals("ubuntu", LinuxBrowser.containerOf(listOf("debian", "ubuntu"), "ubuntu"))
        assertEquals("debian", LinuxBrowser.containerOf(listOf("debian", "ubuntu"), null))
        assertEquals("debian", LinuxBrowser.containerOf(listOf("debian", "ubuntu"), "gone"))
        assertNull(LinuxBrowser.containerOf(emptyList(), "ubuntu"))
    }

    @Test
    fun theChosenBrowserWhileItIsInstalled() {
        assertEquals(chrome, LinuxBrowser.browserOf(listOf(chrome), "google-chrome"))
        assertNull(LinuxBrowser.browserOf(listOf(chrome), "firefox"))
        assertNull(LinuxBrowser.browserOf(listOf(chrome), null))
    }

    @Test
    fun aBrowserStillRunningOrEndedWellOpenedTheLink() {
        assertTrue(LinuxBrowser.isOpened(LaunchStatus(isRunning = true)))
        assertTrue(LinuxBrowser.isOpened(LaunchStatus(isRunning = false, status = 0)))
        assertFalse(LinuxBrowser.isOpened(LaunchStatus(isRunning = false, status = 3)))
        assertFalse(LinuxBrowser.isOpened(LaunchStatus(isRunning = false, status = -1, signal = 9)))
    }

    @Test
    fun theEnvironmentKeepsLinksAwayFromAndroid() {
        assertEquals("", LinuxBrowser.ENVIRONMENT["BROWSER"])
        assertEquals("/run/pc-wayland/wayland-0", LinuxBrowser.ENVIRONMENT["WAYLAND_DISPLAY"])
    }
}
