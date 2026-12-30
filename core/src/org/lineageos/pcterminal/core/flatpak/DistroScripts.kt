package org.lineageos.pcterminal.core.flatpak

/** The package managers of the store's second source: the container's own distro (README, "App store", Sources). */
enum class PackageManager(val code: String, val tool: String) {
    APT("apt", "apt-get"),
    DNF("dnf", "dnf"),
    PACMAN("pacman", "pacman"),
}

/** The container's distro, from its /etc/os-release, and the tools it has. */
data class DistroInfo(val id: String, val name: String, val manager: PackageManager, val hasAppStream: Boolean) {
    /** What the store calls this source: "Ubuntu (apt)". */
    val label: String get() = "$name (${manager.code})"
}

/** An app of the distro's repositories (AppStream's), or a plain package when the distro has no AppStream data. */
data class DistroApp(val packageName: String, val name: String, val summary: String, val componentId: String?) {
    /** The same app's Flathub id, when AppStream names it the reverse-DNS way (org.gimp.GIMP). */
    val flathubId: String? get() = DistroScripts.toFlathubId(componentId)
}

/** A package's page: the version the repositories have, the installed one (null when it is not), sizes in bytes. */
data class DistroDetails(
    val packageName: String,
    val version: String?,
    val installedVersion: String?,
    val downloadBytes: Long?,
    val installedBytes: Long?,
    val summary: String,
    val description: List<String>,
    val homepage: String?,
)

/** An installed app of the distro: a package with a launcher entry in /usr/share/applications. */
data class InstalledPackage(
    val desktopFile: String,
    val name: String,
    val packageName: String,
    val version: String,
    /** A PNG inside the container, for pc-containerd's `icon`; null when the entry names none the store can show. */
    val iconPath: String?,
    val isTerminal: Boolean,
) {
    val flathubId: String? get() = DistroScripts.toFlathubId(desktopFile)
}

/**
 * The scripts of the distro source, for the same runner as [FlatpakScripts] (a pty, the exit mark, as the container's
 * user or root). Search and names come from AppStream (`appstreamcli`) when the container has it, else from the
 * package manager's own search; versions, sizes and descriptions from the package manager. Every query runs with
 * LC_ALL=C (the parsers read English labels) and in `$( )` or a pipe, so no tool sees a terminal and draws a table.
 * Only [isPackageName] names and [cleanQuery] words reach a script, quoted.
 */
object DistroScripts {
    private const val C_LOCALE = "export LC_ALL=C"
    private const val SECTION = "@@"
    private const val MAX_QUERY = 64
    private const val MAX_RESULTS = 60
    private const val APPLICATIONS = "/usr/share/applications"

    private val PACKAGE = Regex("^[A-Za-z0-9][A-Za-z0-9+._-]{0,127}$")
    private val DESKTOP_FILE = Regex("^[A-Za-z0-9][A-Za-z0-9+._-]{0,200}\\.desktop$")
    private val QUERY_JUNK = Regex("[^\\p{L}\\p{N}._ -]+")
    private val SPACES = Regex("\\s+")

    /** Distros by os-release ID or ID_LIKE word; a derivative not listed still gets the tool it has. */
    private val MANAGERS_BY_ID: Map<String, PackageManager> = mapOf(
        "debian" to PackageManager.APT,
        "ubuntu" to PackageManager.APT,
        "fedora" to PackageManager.DNF,
        "rhel" to PackageManager.DNF,
        "centos" to PackageManager.DNF,
        "arch" to PackageManager.PACMAN,
        "archlinux" to PackageManager.PACMAN,
    )

    /** AppStream component kinds that are apps a person opens; addons, fonts, codecs and drivers stay out. */
    private val APP_KINDS = setOf("", "desktop-application", "desktop-app", "desktop", "console-application")

    /** What a plain package search shows: libraries, headers, bindings, translations and data packages left out. */
    private val LIBRARY = Regex(
        "^(lib|python3?-|perl-|ruby-|golang-|rust-|node-|php-|ghc-|ocaml-|lua-|r-cran-|texlive-|fonts?-)|" +
            "-(dev|devel|dbg|dbgsym|debuginfo|debugsource|doc|docs|data|common|headers|static|libs)$|-(l10n|i18n|locale|lang)(-|$)",
    )

    // ---- names and words ------------------------------------------------------------------------

    fun isPackageName(text: String): Boolean = PACKAGE.matches(text)

    /** Letters, digits, dots, dashes and spaces; words never start with a dash, so no tool reads one as an option. */
    fun cleanQuery(query: String): String = query.replace(QUERY_JUNK, " ").split(SPACES)
        .map { it.trimStart('-', '.') }.filter { it.isNotEmpty() }.joinToString(" ").take(MAX_QUERY).trim()

    fun toFlathubId(componentId: String?): String? = componentId?.removeSuffix(".desktop")?.takeIf(Flathub::isAppId)

    private fun quote(text: String): String = "'" + text.replace("'", "'\\''") + "'"

    private fun checked(packageName: String): String = quote(packageName.also { require(isPackageName(it)) { "not a package" } })

    // ---- the distro -----------------------------------------------------------------------------

    fun detect(): FlatpakTask = FlatpakTask(
        "$C_LOCALE; [ -r /etc/os-release ] && . /etc/os-release; " +
            "printf '@@id\\t%s\\n@@like\\t%s\\n@@name\\t%s\\n' \"\$ID\" \"\$ID_LIKE\" \"\$NAME\"; " +
            "for t in apt-get dnf pacman appstreamcli; do command -v \$t >/dev/null 2>&1 && printf '@@has\\t%s\\n' \$t; done; exit 0",
        isRoot = false,
    )

    fun parseInfo(output: String): DistroInfo? {
        val values = keyValuesOf(output).groupBy({ it.first }, { it.second })
        val id = values["id"]?.firstOrNull().orEmpty().trim()
        val tools = values["has"].orEmpty().map { it.trim() }.toSet()
        val words = listOf(id) + values["like"]?.firstOrNull().orEmpty().split(' ')
        val manager = words.firstNotNullOfOrNull { MANAGERS_BY_ID[it.trim()] }?.takeIf { it.tool in tools }
            ?: PackageManager.entries.firstOrNull { it.tool in tools } ?: return null
        val name = values["name"]?.firstOrNull().orEmpty().trim().removeSuffix(" GNU/Linux").ifBlank { id.ifBlank { manager.code } }
        return DistroInfo(id, name, manager, "appstreamcli" in tools)
    }

    // ---- search ---------------------------------------------------------------------------------

    private val PLAIN_SEARCHES: Map<PackageManager, (String) -> String> = mapOf(
        PackageManager.APT to { words -> "apt-cache search -- $words" },
        PackageManager.DNF to { words -> "dnf -q search $words" },
        PackageManager.PACMAN to { words -> "pacman -Ss $words" },
    )

    /** dnf keeps its metadata in root's cache (the daemon's update check fills it): its queries run as root. */
    private fun isRootQuery(manager: PackageManager): Boolean = manager == PackageManager.DNF

    /** AppStream's apps under `@@appstream` (when it is there), then the package manager's own search under `@@packages`. */
    fun search(manager: PackageManager, query: String): FlatpakTask {
        val text = cleanQuery(query)
        val words = text.split(' ').filter { it.isNotEmpty() }.joinToString(" ") { quote(it) }
        val appStream = "if command -v appstreamcli >/dev/null 2>&1; then echo @@appstream; " +
            "out=\$(appstreamcli search ${quote(text)} 2>/dev/null) && printf '%s\\n' \"\$out\"; fi"
        val plain = "echo @@packages; out=\$(${PLAIN_SEARCHES.getValue(manager)(words)} 2>/dev/null | head -n 600); printf '%s\\n' \"\$out\""
        return FlatpakTask("$C_LOCALE; $appStream; $plain; exit 0", isRootQuery(manager))
    }

    fun parseSearch(manager: PackageManager, output: String, query: String): List<DistroApp> {
        val sections = sectionsOf(output)
        val apps = parseAppStream(sections["appstream"].orEmpty())
        if (apps.isNotEmpty()) return apps.distinctBy { it.packageName }.take(MAX_RESULTS)
        val packages = PLAIN_PARSERS.getValue(manager)(sections["packages"].orEmpty()).filterNot { LIBRARY.containsMatchIn(it.packageName) }
        return rank(packages.distinctBy { it.packageName }, cleanQuery(query).lowercase()).take(MAX_RESULTS)
    }

    /** `appstreamcli search`: blocks of "Key: value" lines between `---` lines. */
    private fun parseAppStream(lines: List<String>): List<DistroApp> = blocksOf(lines).mapNotNull { fields ->
        val identifier = fields["Identifier"].orEmpty()
        val kind = identifier.substringAfter(" [", "").substringBefore(']')
        val packageName = fields["Package"]?.substringBefore(' ')?.takeIf(::isPackageName) ?: return@mapNotNull null
        if (kind !in APP_KINDS) return@mapNotNull null
        DistroApp(packageName, fields["Name"].orEmpty().ifBlank { packageName }, fields["Summary"].orEmpty(), identifier.substringBefore(" [").ifBlank { null })
    }

    private fun blocksOf(lines: List<String>): List<Map<String, String>> {
        val blocks = mutableListOf<MutableMap<String, String>>(mutableMapOf())
        for (line in lines) {
            if (line.trim() == "---") {
                blocks += mutableMapOf<String, String>()
                continue
            }
            val key = line.substringBefore(": ", "").trim()
            if (key.isNotEmpty() && !line.startsWith(" ")) blocks.last().putIfAbsent(key, line.substringAfter(": ").trim())
        }
        return blocks.filter { it.isNotEmpty() }
    }

    private val DNF_LINE = Regex("^\\s*([A-Za-z0-9][A-Za-z0-9+._-]*)\\.(x86_64|noarch|i686|aarch64)(?:\\s+:\\s+|\\s+)(.*)$")
    private val PACMAN_LINE = Regex("^([A-Za-z0-9._-]+)/([A-Za-z0-9][A-Za-z0-9+._-]*)\\s+\\S+.*$")

    private val PLAIN_PARSERS: Map<PackageManager, (List<String>) -> List<DistroApp>> = mapOf(
        // apt-cache search: "name - summary".
        PackageManager.APT to { lines ->
            lines.mapNotNull { line ->
                val name = line.substringBefore(" - ", "").trim().takeIf(::isPackageName) ?: return@mapNotNull null
                DistroApp(name, name, line.substringAfter(" - ").trim(), null)
            }
        },
        // dnf 4 "name.arch : summary", dnf 5 " name.arch<tab>summary"; the 32-bit copies of a package stay out.
        PackageManager.DNF to { lines ->
            lines.mapNotNull { DNF_LINE.find(it) }.filter { it.groupValues[2] != "i686" }
                .map { DistroApp(it.groupValues[1], it.groupValues[1], it.groupValues[3].trim(), null) }
        },
        // pacman -Ss: "repo/name version [installed]", the summary indented on the next line.
        PackageManager.PACMAN to { lines ->
            val apps = mutableListOf<DistroApp>()
            for (line in lines) {
                val header = PACMAN_LINE.find(line)
                if (header != null) apps += DistroApp(header.groupValues[2], header.groupValues[2], "", null)
                val last = apps.lastOrNull()
                if (header == null && last != null && line.startsWith(" ") && last.summary.isEmpty()) apps[apps.lastIndex] = last.copy(summary = line.trim())
            }
            apps
        },
    )

    /** The package named like the words first, then names with them, then the rest (summaries only). */
    private fun rank(apps: List<DistroApp>, query: String): List<DistroApp> = apps.sortedBy { app ->
        val name = app.packageName.lowercase()
        listOf(name == query, query in name).indexOfFirst { it }.takeIf { it >= 0 } ?: 2
    }

    // ---- an app's page --------------------------------------------------------------------------

    private val DETAILS: Map<PackageManager, (String) -> String> = mapOf(
        PackageManager.APT to { p ->
            "out=\$(apt-cache show --no-all-versions $p 2>/dev/null) || exit 1; printf '%s\\n' \"\$out\"; " +
                "v=\$(dpkg-query -W -f='\${Status}|\${Version}' $p 2>/dev/null) || v=; printf '@@installed\\t%s\\n' \"\$v\""
        },
        PackageManager.DNF to { p ->
            "if command -v dnf5 >/dev/null 2>&1; then d='%{download_size}'; i='%{install_size}'; else d='%{downloadsize}'; i='%{installsize}'; fi; " +
                "out=\$(dnf -q repoquery --latest-limit 1 --arch x86_64,noarch --qf \"@@pkg\\t%{version}-%{release}\\t\$d\\t\$i\\t%{url}\\t%{summary}\\n\" $p 2>/dev/null) " +
                "&& [ -n \"\$out\" ] || exit 1; printf '%s\\n' \"\$out\" | head -n 1; echo @@description; " +
                "dnf -q repoquery --latest-limit 1 --arch x86_64,noarch --qf '%{description}\\n' $p 2>/dev/null; " +
                "v=\$(rpm -q --qf '%{version}-%{release}' $p 2>/dev/null) || v=; printf '@@installed\\t%s\\n' \"\$v\""
        },
        PackageManager.PACMAN to { p ->
            "out=\$(pacman -Si $p 2>/dev/null) || exit 1; printf '%s\\n' \"\$out\"; " +
                "v=\$(pacman -Q $p 2>/dev/null) || v=; printf '@@installed\\t%s\\n' \"\$v\""
        },
    )

    fun details(manager: PackageManager, packageName: String): FlatpakTask =
        FlatpakTask("$C_LOCALE; ${DETAILS.getValue(manager)(checked(packageName))}", isRootQuery(manager))

    fun parseDetails(manager: PackageManager, packageName: String, output: String): DistroDetails? {
        val values = keyValuesOf(output).toMap()
        return DETAIL_PARSERS.getValue(manager)(packageName, sectionsOf(output), values)
    }

    /** Each tool's parser gets the sections and the `@@key<tab>value` lines (`installed`, and dnf's `pkg`). */
    private val DETAIL_PARSERS: Map<PackageManager, (String, Map<String, List<String>>, Map<String, String>) -> DistroDetails?> = mapOf(
        PackageManager.APT to { name, sections, values -> parseAptDetails(name, sections[""].orEmpty(), values["installed"].orEmpty().trim()) },
        PackageManager.DNF to { name, sections, values -> parseDnfDetails(name, sections, values) },
        PackageManager.PACMAN to { name, sections, values -> parsePacmanDetails(name, sections[""].orEmpty(), values["installed"].orEmpty().trim()) },
    )

    // apt-cache show: "Key: value" fields; the description's long part is indented, " ." between paragraphs.
    private fun parseAptDetails(name: String, lines: List<String>, installed: String): DistroDetails? {
        val fields = linkedMapOf<String, String>()
        val long = mutableListOf<String>()
        var isDescription = false
        for (line in lines) {
            if (line.isBlank()) {
                if (fields.isNotEmpty()) break
                continue
            }
            if (line.startsWith(" ")) {
                if (isDescription) long += line.trim()
                continue
            }
            val key = line.substringBefore(':', "")
            if (key.isEmpty()) continue
            fields.putIfAbsent(key, line.substringAfter(':').trim())
            isDescription = key == "Description" || key == "Description-en"
        }
        val version = fields["Version"] ?: return null
        return DistroDetails(
            packageName = name,
            version = version,
            installedVersion = installed.takeIf { it.startsWith("install ok installed") }?.substringAfter('|')?.ifBlank { null },
            downloadBytes = fields["Size"]?.toLongOrNull(),
            installedBytes = fields["Installed-Size"]?.toLongOrNull()?.times(KIB),
            summary = (fields["Description-en"] ?: fields["Description"]).orEmpty(),
            description = paragraphsOf(long) { it == "." },
            homepage = fields["Homepage"]?.takeIf(::isWebLink),
        )
    }

    // dnf repoquery: one "@@pkg" row (version, sizes, url, summary), the description under "@@description".
    private fun parseDnfDetails(name: String, sections: Map<String, List<String>>, values: Map<String, String>): DistroDetails? {
        val columns = values["pkg"]?.split('\t') ?: return null
        return DistroDetails(
            packageName = name,
            version = columns.getOrNull(0)?.ifBlank { null },
            installedVersion = values["installed"].orEmpty().trim().ifBlank { null },
            downloadBytes = columns.getOrNull(1)?.let(::parseSize),
            installedBytes = columns.getOrNull(2)?.let(::parseSize),
            summary = columns.getOrNull(4).orEmpty().trim(),
            description = paragraphsOf(sections["description"].orEmpty()) { it.isBlank() },
            homepage = columns.getOrNull(3)?.takeIf(::isWebLink),
        )
    }

    // pacman -Si: "Key   : value" (the first repository's block).
    private fun parsePacmanDetails(name: String, lines: List<String>, installed: String): DistroDetails? {
        val fields = linkedMapOf<String, String>()
        for (line in lines) {
            if (line.isBlank() && fields.isNotEmpty()) break
            val key = line.substringBefore(" : ", "").trim()
            if (key.isNotEmpty()) fields.putIfAbsent(key, line.substringAfter(" : ").trim())
        }
        val version = fields["Version"] ?: return null
        return DistroDetails(
            packageName = name,
            version = version,
            installedVersion = installed.substringAfter(' ', "").ifBlank { null },
            downloadBytes = fields["Download Size"]?.let(::parseSize),
            installedBytes = fields["Installed Size"]?.let(::parseSize),
            summary = fields["Description"].orEmpty(),
            description = emptyList(),
            homepage = fields["URL"]?.takeIf(::isWebLink),
        )
    }

    private fun paragraphsOf(lines: List<String>, isBreak: (String) -> Boolean): List<String> {
        val paragraphs = mutableListOf(StringBuilder())
        for (line in lines) {
            if (isBreak(line.trim())) {
                paragraphs += StringBuilder()
                continue
            }
            paragraphs.last().append(' ').append(line.trim())
        }
        return paragraphs.map { it.toString().trim() }.filter { it.isNotEmpty() }
    }

    private val SIZE = Regex("^([0-9]+(?:\\.[0-9]+)?)\\s*([KMGT]?)(?:i?B)?$")
    private val UNITS = mapOf("" to 1L, "K" to KIB, "M" to KIB * KIB, "G" to KIB * KIB * KIB, "T" to KIB * KIB * KIB * KIB)

    /** "43000000", "39.50 MiB", "41 M": bytes, or null. */
    fun parseSize(text: String): Long? {
        val match = SIZE.find(text.trim()) ?: return null
        return (match.groupValues[1].toDouble() * UNITS.getValue(match.groupValues[2])).toLong()
    }

    private fun isWebLink(url: String): Boolean = url.startsWith("https://") || url.startsWith("http://")

    // ---- installed apps -------------------------------------------------------------------------

    /** The package that owns a file, as "name<tab>version"; nothing when no package does. */
    private val OWNERS: Map<PackageManager, String> = mapOf(
        PackageManager.APT to "owner() { p=\$(dpkg-query -S \"\$1\" 2>/dev/null | grep -v '^diversion' | head -n 1 | sed 's/[:,].*//'); " +
            "[ -n \"\$p\" ] && printf '%s\\t%s' \"\$p\" \"\$(dpkg-query -W -f='\${Version}' \"\$p\" 2>/dev/null)\"; }",
        PackageManager.DNF to "owner() { r=\$(rpm -qf --qf '%{name}\\t%{version}-%{release}\\n' \"\$1\" 2>/dev/null) || return 0; printf '%s' \"\$r\" | head -n 1; }",
        PackageManager.PACMAN to "owner() { pacman -Qo \"\$1\" 2>/dev/null | sed -n 's/^.* is owned by \\([^ ]*\\) \\([^ ]*\\)\$/\\1\\t\\2/p' | head -n 1; }",
    )

    /**
     * The launcher entries of /usr/share/applications a package owns (not hidden), one `@@app` row each: the file, its
     * Name, the package and version, a PNG of its icon (hicolor 128 px or so, else pixmaps) and Terminal.
     */
    fun installed(manager: PackageManager): FlatpakTask = FlatpakTask(
        "$C_LOCALE; ${OWNERS.getValue(manager)}; " +
            "for f in $APPLICATIONS/*.desktop; do [ -f \"\$f\" ] || continue; " +
            "grep -qiE '^(NoDisplay|Hidden)=true' \"\$f\" && continue; " +
            "r=\$(owner \"\$f\"); [ -n \"\$r\" ] || continue; " +
            "n=\$(sed -n 's/^Name=//p' \"\$f\" | head -n 1); i=\$(sed -n 's/^Icon=//p' \"\$f\" | head -n 1); " +
            "t=false; grep -qi '^Terminal=true' \"\$f\" && t=true; p=; " +
            "case \"\$i\" in /*.png) p=\$i ;; ?*) for s in 128x128 256x256 96x96 64x64 48x48; do " +
            "[ -f \"/usr/share/icons/hicolor/\$s/apps/\$i.png\" ] && { p=\"/usr/share/icons/hicolor/\$s/apps/\$i.png\"; break; }; done; " +
            "[ -z \"\$p\" ] && [ -f \"/usr/share/pixmaps/\$i.png\" ] && p=\"/usr/share/pixmaps/\$i.png\" ;; esac; " +
            "printf '@@app\\t%s\\t%s\\t%s\\t%s\\t%s\\n' \"\${f##*/}\" \"\$n\" \"\$r\" \"\$p\" \"\$t\"; done; exit 0",
        isRoot = false,
    )

    fun parseInstalled(output: String): List<InstalledPackage> = keyValuesOf(output).filter { it.first == "app" }.mapNotNull { (_, value) ->
        val columns = value.split('\t')
        val file = columns.getOrNull(0)?.takeIf { DESKTOP_FILE.matches(it) } ?: return@mapNotNull null
        val packageName = columns.getOrNull(2)?.trim()?.takeIf(::isPackageName) ?: return@mapNotNull null
        InstalledPackage(
            desktopFile = file,
            name = columns.getOrNull(1).orEmpty().trim().ifBlank { file.removeSuffix(".desktop") },
            packageName = packageName,
            version = columns.getOrNull(3).orEmpty().trim(),
            iconPath = columns.getOrNull(4)?.trim()?.takeIf { it.startsWith("/") && it.endsWith(".png") },
            isTerminal = columns.getOrNull(5)?.trim() == "true",
        )
    }.distinctBy { it.packageName }

    // ---- Flathub apps the distro also has ---------------------------------------------------------

    /** Each Flathub id AppStream knows (as itself or as a desktop id), with its package: `@@found<tab>id<tab>package`. */
    fun lookup(flathubIds: List<String>): FlatpakTask {
        val ids = flathubIds.filter(Flathub::isAppId).distinct().joinToString(" ") { quote(it) }
        return FlatpakTask(
            "$C_LOCALE; command -v appstreamcli >/dev/null 2>&1 || exit 0; for id in $ids; do " +
                "out=\$(appstreamcli get \"\$id\" 2>/dev/null) || out=\$(appstreamcli get \"\$id.desktop\" 2>/dev/null) || continue; " +
                "p=\$(printf '%s\\n' \"\$out\" | sed -n 's/^Package: *//p' | head -n 1); " +
                "[ -n \"\$p\" ] && printf '@@found\\t%s\\t%s\\n' \"\$id\" \"\$p\"; done; exit 0",
            isRoot = false,
        )
    }

    fun parseLookup(output: String): Map<String, String> = keyValuesOf(output).filter { it.first == "found" }.mapNotNull { (_, value) ->
        val id = value.substringBefore('\t').trim().takeIf(Flathub::isAppId) ?: return@mapNotNull null
        val packageName = value.substringAfter('\t', "").trim().substringBefore(' ').takeIf(::isPackageName) ?: return@mapNotNull null
        id to packageName
    }.toMap()

    // ---- changes, as root -----------------------------------------------------------------------

    private const val APT_OPTIONS = "-y -o APT::Status-Fd=1 -o DPkg::Lock::Timeout=120 -o Dpkg::Options::=--force-confold"

    /**
     * Install with the lists the container has, and when that fails, refreshed. Arch refreshes only together with the
     * whole system (-Syu): a partial upgrade is not supported there.
     */
    private val INSTALLS: Map<PackageManager, (String) -> String> = mapOf(
        PackageManager.APT to { p ->
            "export DEBIAN_FRONTEND=noninteractive; apt-get install $APT_OPTIONS $p || { apt-get update && apt-get install $APT_OPTIONS $p; }"
        },
        PackageManager.DNF to { p -> "dnf -y install $p" },
        PackageManager.PACMAN to { p -> "pacman -S --needed --noconfirm $p || pacman -Syu --needed --noconfirm $p" },
    )

    /** The package and what was installed only for it. */
    private val REMOVES: Map<PackageManager, (String) -> String> = mapOf(
        PackageManager.APT to { p -> "export DEBIAN_FRONTEND=noninteractive; apt-get remove --autoremove $APT_OPTIONS $p" },
        PackageManager.DNF to { p -> "dnf -y remove $p" },
        PackageManager.PACMAN to { p -> "pacman -Rns --noconfirm $p" },
    )

    fun install(manager: PackageManager, packageName: String): FlatpakTask =
        FlatpakTask("$C_LOCALE; ${INSTALLS.getValue(manager)(checked(packageName))}", isRoot = true)

    fun remove(manager: PackageManager, packageName: String): FlatpakTask =
        FlatpakTask("$C_LOCALE; ${REMOVES.getValue(manager)(checked(packageName))}", isRoot = true)

    /**
     * Starts the entry's Exec (field codes removed) in a session of its own, as [FlatpakScripts.open] does, so it
     * outlives the pty; its window comes back through the compositor.
     */
    fun open(desktopFile: String): FlatpakTask {
        require(DESKTOP_FILE.matches(desktopFile)) { "not a desktop file" }
        val file = quote("$APPLICATIONS/$desktopFile")
        return FlatpakTask(
            "e=\$(sed -n 's/^Exec=//p' $file | head -n 1 | sed 's/ *%[A-Za-z]//g'); [ -n \"\$e\" ] || exit 1; " +
                "S=\$(command -v setsid); nohup \$S /bin/sh -c \"exec \$e\" >/dev/null 2>&1 </dev/null &",
            isRoot = false,
        )
    }

    // ---- reading the output ---------------------------------------------------------------------

    private fun linesOf(output: String): List<String> = FlatpakScripts.stripMark(output).lineSequence().map { it.trimEnd('\r') }.toList()

    /** The `@@key<tab>value` lines. */
    private fun keyValuesOf(output: String): List<Pair<String, String>> = linesOf(output)
        .filter { it.startsWith(SECTION) && '\t' in it }
        .map { it.removePrefix(SECTION).substringBefore('\t') to it.substringAfter('\t') }

    /** The lines under each `@@name` line (the ones before any under ""); `@@key<tab>value` lines left out. */
    private fun sectionsOf(output: String): Map<String, List<String>> {
        val sections = linkedMapOf<String, MutableList<String>>("" to mutableListOf())
        var current = ""
        for (line in linesOf(output)) {
            val isMarker = line.startsWith(SECTION)
            if (isMarker && '\t' !in line) {
                current = line.removePrefix(SECTION).trim()
                sections.getOrPut(current) { mutableListOf() }
                continue
            }
            if (isMarker) continue
            sections.getValue(current).add(line)
        }
        return sections
    }

    private const val KIB = 1024L
}

/**
 * How far a package manager's install, removal or upgrade is, and whether it began changing the system (from then on
 * it is not stopped). apt reports itself (APT::Status-Fd): `dlstatus` while it downloads (the first half here) and
 * `pmstatus` while dpkg works (the second); dnf and pacman draw "n/m ... p%" lines as flatpak does.
 */
object DistroProgress {
    private val APT_STATUS = Regex("(dlstatus|pmstatus):.*?:([0-9]+(?:\\.[0-9]+)?):")

    /** The text each tool prints when it starts changing the system. */
    private val COMMIT_MARKS: Map<PackageManager, String> = mapOf(
        PackageManager.APT to "pmstatus:",
        PackageManager.DNF to "Running transaction",
        PackageManager.PACMAN to ":: Processing package changes",
    )

    private val PARSERS: Map<PackageManager, (String) -> Float?> = mapOf(
        PackageManager.APT to { output -> parseApt(output) },
        PackageManager.DNF to { output -> FlatpakProgress.parse(output) },
        PackageManager.PACMAN to { output -> FlatpakProgress.parse(output) },
    )

    private val APT_PHASES: Map<String, Float> = mapOf("dlstatus" to 0f, "pmstatus" to 0.5f)

    fun parse(manager: PackageManager, output: String): Float? = PARSERS.getValue(manager)(output)

    fun isCommitted(manager: PackageManager, output: String): Boolean = COMMIT_MARKS.getValue(manager) in output

    private fun parseApt(output: String): Float? {
        val last = APT_STATUS.findAll(output).lastOrNull() ?: return null
        val percent = last.groupValues[2].toFloat().coerceIn(0f, 100f) / 100f
        return APT_PHASES.getValue(last.groupValues[1]) + percent / 2
    }
}
