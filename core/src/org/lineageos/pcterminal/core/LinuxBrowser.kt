package org.lineageos.pcterminal.core

/**
 * A desktop entry of a container (PROTOCOL.md, `apps` version 2): what the browser list shows and how to run it.
 * [execArgs] keeps the field codes (`%u`, `%U`...); from a daemon that only answers version 1 it is `argv`, without them.
 */
data class DesktopApp(
    val id: String,
    val name: String,
    val execArgs: List<String>,
    val icon: String = "",
    val mimeTypes: List<String> = emptyList(),
    val file: String = "",
)

/** Where a link an Android app opened goes (README, "Linux browser"). */
enum class LinkRoute {
    /** To the browser of a container. */
    LINUX,

    /** To an Android browser: a Linux app handed the link to Android, through the compositor. */
    ANDROID,

    /** Not an http or https link: nothing runs. */
    REFUSED,
}

/**
 * The Linux browser (README, "Linux browser"): Android's http and https links opened by a browser in a container,
 * with the link as one argument of the command (never a shell line).
 */
object LinuxBrowser {
    const val HTTPS_HANDLER = "x-scheme-handler/https"

    /**
     * The compositor (PcWayland) opens in Android what a container's xdg-open hands it. Sent back to the container,
     * such a link would come round again: Linux app, Android, Linux browser, Android...
     */
    const val COMPOSITOR_PACKAGE = "org.lineageos.pcwayland"

    /** Far below the daemon's 64 KiB request line, and longer than any link a browser keeps. */
    const val MAX_URL_CHARS = 16_000

    const val XDG_OPEN = "xdg-open"

    /** The X11 bundle (/run/pc-x11): its "Android" entry and its xdg-open send links to Android, not to a browser. */
    private const val BUNDLE = "/run/pc-x11/"

    /** The scheme first, so the link never reads as an option of the browser (`--...`). */
    private val WEB_URL = Regex("https?://\\S+", RegexOption.IGNORE_CASE)

    /** Field codes the link takes the place of (Desktop Entry spec); a browser listed for https takes a URL in any. */
    private val LINK_CODES = setOf('u', 'U', 'f', 'F')

    /**
     * Over pc-containerd's `exec` defaults: the display as PcWayland's launcher sets it (its `Launch.environment`), and
     * an empty BROWSER. The default BROWSER is the bundle's xdg-open, which the distro's xdg-open falls back to when no
     * Linux app takes the link: it would hand the link back to Android. Empty, xdg-utils tries its list of browsers.
     */
    val ENVIRONMENT: Map<String, String> = mapOf(
        "WAYLAND_DISPLAY" to "/run/pc-wayland/wayland-0",
        "DISPLAY" to ":0",
        "XDG_SESSION_TYPE" to "wayland",
        "GDK_BACKEND" to "wayland,x11",
        "QT_QPA_PLATFORM" to "wayland;xcb",
        "MOZ_ENABLE_WAYLAND" to "1",
        "ELECTRON_OZONE_PLATFORM_HINT" to "wayland",
        "BROWSER" to "",
    )

    fun isWebUrl(url: String): Boolean = url.length <= MAX_URL_CHARS && WEB_URL.matches(url) && url.none { it.isISOControl() }

    /** [caller] is the package that started the Activity, when Android says it. */
    fun routeOf(url: String, caller: String?): LinkRoute = when {
        !isWebUrl(url) -> LinkRoute.REFUSED
        caller == COMPOSITOR_PACKAGE -> LinkRoute.ANDROID
        else -> LinkRoute.LINUX
    }

    /** The https handlers among [apps], without the bundle's entry that sends links to Android. */
    fun browsersOf(apps: List<DesktopApp>): List<DesktopApp> = apps.filter { HTTPS_HANDLER in it.mimeTypes && !isBundle(it) }

    /** [chosen] while it still exists, else the first container; null without containers. */
    fun containerOf(containers: List<String>, chosen: String?): String? = chosen?.takeIf { it in containers } ?: containers.firstOrNull()

    /** The browser [chosenId] names while it is installed; null means xdg-open, the container's own default. */
    fun browserOf(browsers: List<DesktopApp>, chosenId: String?): DesktopApp? = browsers.firstOrNull { it.id == chosenId }

    /** The argv that opens [url]: the browser's Exec with its field codes filled, or `xdg-open <url>`. */
    fun commandOf(url: String, browser: DesktopApp?): List<String> {
        val app = browser?.takeIf { it.execArgs.isNotEmpty() } ?: return listOf(XDG_OPEN, url)
        val words = app.execArgs.flatMap { expandWord(it, app, url) }
        return if (app.execArgs.any(::hasLinkCode)) words else words + url
    }

    /** Still running after the wait (a browser that opened its window) or ended with 0 (handed to a running copy). */
    fun isOpened(status: LaunchStatus): Boolean = status.isRunning || status.status == 0

    private fun isBundle(app: DesktopApp): Boolean =
        app.file.startsWith(BUNDLE) || app.execArgs.firstOrNull()?.startsWith(BUNDLE) == true

    private fun hasLinkCode(word: String): Boolean = codesOf(word).any { it in LINK_CODES }

    /** The field codes of [word]; `%%` is a percent sign, not a code. */
    private fun codesOf(word: String): List<Char> {
        val codes = mutableListOf<Char>()
        var i = 0
        while (i < word.length - 1) {
            if (word[i] != '%') {
                i++
                continue
            }
            codes += word[i + 1]
            i += 2
        }
        return codes
    }

    // `%i` is two words or none; a word that is only a code with nothing to put in its place goes away.
    private fun expandWord(word: String, app: DesktopApp, url: String): List<String> {
        if (word == "%i") return app.icon.takeIf { it.isNotEmpty() }?.let { listOf("--icon", it) }.orEmpty()
        val expanded = buildString {
            var i = 0
            while (i < word.length) {
                if (word[i] != '%' || i == word.length - 1) {
                    append(word[i])
                    i++
                    continue
                }
                append(fillCode(word[i + 1], app, url))
                i += 2
            }
        }
        val isOnlyCode = word.length == 2 && word[0] == '%' && word != "%%"
        return listOf(expanded).filterNot { it.isEmpty() && isOnlyCode }
    }

    // %c the name, %% a percent sign, the link codes the link; %k and the deprecated codes go away.
    private fun fillCode(code: Char, app: DesktopApp, url: String): String = when (code) {
        in LINK_CODES -> url
        'c' -> app.name
        '%' -> "%"
        else -> ""
    }
}
