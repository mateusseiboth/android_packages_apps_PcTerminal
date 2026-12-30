package org.lineageos.pcterminal.core.flatpak

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class DistroScriptsTest {
    @Test
    fun detectsTheDistroAndItsPackageManager() {
        val ubuntu = DistroScripts.parseInfo(
            "@@id\tubuntu\r\n@@like\tdebian\r\n@@name\tUbuntu\r\n@@has\tapt-get\r\n@@has\tappstreamcli\r\n__PCSTORE_EXIT=0\r\n",
        )!!
        assertEquals(PackageManager.APT, ubuntu.manager)
        assertEquals("Ubuntu (apt)", ubuntu.label)
        assertTrue(ubuntu.hasAppStream)

        val fedora = DistroScripts.parseInfo("@@id\tfedora\n@@like\t\n@@name\tFedora Linux\n@@has\tdnf\n")!!
        assertEquals(PackageManager.DNF, fedora.manager)
        assertFalse(fedora.hasAppStream)

        val debian = DistroScripts.parseInfo("@@id\tdebian\n@@name\tDebian GNU/Linux\n@@has\tapt-get\n")!!
        assertEquals("Debian (apt)", debian.label)

        // A derivative is known by ID_LIKE; a distro without one of the three tools has no source.
        assertEquals(PackageManager.PACMAN, DistroScripts.parseInfo("@@id\tcachyos\n@@like\tarch\n@@name\tCachyOS\n@@has\tpacman\n")!!.manager)
        assertNull(DistroScripts.parseInfo("@@id\talpine\n@@name\tAlpine Linux\n"))
        assertNull(DistroScripts.parseInfo("@@id\tfedora\n@@name\tFedora Linux\n"))
    }

    @Test
    fun keepsOnlySafeSearchWordsAndPackageNames() {
        assertEquals("photo editor rm", DistroScripts.cleanQuery("  photo; editor\$(rm) "))
        assertEquals("g", DistroScripts.cleanQuery("g++"))
        assertTrue(DistroScripts.isPackageName("libreoffice-writer"))
        assertTrue(DistroScripts.isPackageName("NetworkManager"))
        assertFalse(DistroScripts.isPackageName("-rf"))
        assertFalse(DistroScripts.isPackageName("a b"))
        assertFalse(DistroScripts.isPackageName("x'y"))
    }

    @Test
    fun readsAppStreamSearchResults() {
        val output = """
            @@appstream
            Identifier: org.gimp.GIMP [desktop-application]
            Name: GNU Image Manipulation Program
            Summary: Create images and edit photographs
            Package: gimp
            Homepage: https://www.gimp.org/
            ---
            Identifier: gimp-help-en [addon]
            Name: GIMP help
            Summary: Help files
            Package: gimp-help-en
            ---
            Identifier: htop.desktop [desktop-application]
            Name: Htop
            Summary: Interactive process viewer
            Package: htop
            @@packages
        """.trimIndent()
        val apps = DistroScripts.parseSearch(PackageManager.APT, output, "gimp")
        assertEquals(listOf("gimp", "htop"), apps.map { it.packageName })
        assertEquals("org.gimp.GIMP", apps[0].flathubId)
        assertEquals("GNU Image Manipulation Program", apps[0].name)
        assertNull(apps[1].flathubId)
    }

    @Test
    fun fallsBackToPlainPackageSearch() {
        val apt = "@@packages\ngimp - GNU Image Manipulation Program\nlibgimp2.0 - Libraries\ngimp-data - Data files\npython3-gimp - Bindings\n"
        assertEquals(listOf("gimp"), DistroScripts.parseSearch(PackageManager.APT, apt, "gimp").map { it.packageName })

        val dnf4 = "@@packages\n=== Name Exactly Matched: gimp ===\ngimp.x86_64 : GNU Image Manipulation Program\ngimp-devel.x86_64 : Headers\n"
        val dnf5 = "@@packages\nMatched fields: name (exact)\n gimp.x86_64\tGNU Image Manipulation Program\n gimp-libs.i686\tLibraries\n"
        assertEquals(listOf("gimp"), DistroScripts.parseSearch(PackageManager.DNF, dnf4, "gimp").map { it.packageName })
        assertEquals("GNU Image Manipulation Program", DistroScripts.parseSearch(PackageManager.DNF, dnf5, "gimp").single().summary)

        val pacman = "@@packages\nextra/gimp 3.0.4-1 [installed]\n    GNU Image Manipulation Program\nextra/gimp-help-de 2.10-1\n    German help\n"
        val found = DistroScripts.parseSearch(PackageManager.PACMAN, pacman, "gimp")
        assertEquals(listOf("gimp", "gimp-help-de"), found.map { it.packageName })
        assertEquals("GNU Image Manipulation Program", found[0].summary)
    }

    @Test
    fun readsAptDetails() {
        val output = "Package: gimp\nVersion: 2.10.36-3\nInstalled-Size: 20480\nHomepage: https://www.gimp.org/\n" +
            "Description-en: GNU Image Manipulation Program\n GIMP is an advanced picture editor.\n .\n It can be used as a paint program.\n" +
            "Size: 4194304\n\n@@installed\tinstall ok installed|2.10.36-3\n"
        val details = DistroScripts.parseDetails(PackageManager.APT, "gimp", output)!!
        assertEquals("2.10.36-3", details.version)
        assertEquals("2.10.36-3", details.installedVersion)
        assertEquals(4194304L, details.downloadBytes)
        assertEquals(20480L * 1024, details.installedBytes)
        assertEquals("GNU Image Manipulation Program", details.summary)
        assertEquals(listOf("GIMP is an advanced picture editor.", "It can be used as a paint program."), details.description)
        assertEquals("https://www.gimp.org/", details.homepage)

        val notInstalled = DistroScripts.parseDetails(PackageManager.APT, "gimp", "Package: gimp\nVersion: 1\n@@installed\t\n")!!
        assertNull(notInstalled.installedVersion)
        assertNull(DistroScripts.parseDetails(PackageManager.APT, "gimp", "@@installed\t\n"))
    }

    @Test
    fun readsDnfDetails() {
        val output = "@@pkg\t3.0.4-1.fc43\t43000000\t160000000\thttps://www.gimp.org/\tGNU Image Manipulation Program\n" +
            "@@description\nGIMP is an image editor.\nIt has layers.\n@@installed\t\n"
        val details = DistroScripts.parseDetails(PackageManager.DNF, "gimp", output)!!
        assertEquals("3.0.4-1.fc43", details.version)
        assertEquals(43000000L, details.downloadBytes)
        assertEquals(160000000L, details.installedBytes)
        assertEquals(listOf("GIMP is an image editor. It has layers."), details.description)
        assertNull(details.installedVersion)
    }

    @Test
    fun readsPacmanDetails() {
        val output = "Repository      : extra\nName            : gimp\nVersion         : 3.0.4-1\nDescription     : GNU Image Manipulation Program\n" +
            "URL             : https://www.gimp.org/\nDownload Size   : 39.50 MiB\nInstalled Size  : 160.00 MiB\n\n@@installed\tgimp 3.0.4-1\n"
        val details = DistroScripts.parseDetails(PackageManager.PACMAN, "gimp", output)!!
        assertEquals("3.0.4-1", details.version)
        assertEquals("3.0.4-1", details.installedVersion)
        assertEquals((39.5 * 1024 * 1024).toLong(), details.downloadBytes)
        assertEquals(160L * 1024 * 1024, details.installedBytes)
        assertEquals("GNU Image Manipulation Program", details.summary)
    }

    @Test
    fun readsInstalledDesktopApps() {
        val output = "@@app\tgimp.desktop\tGIMP\tgimp\t2.10.36-3\t/usr/share/icons/hicolor/128x128/apps/gimp.png\tfalse\r\n" +
            "@@app\torg.gnome.TextEditor.desktop\tText Editor\tgnome-text-editor\t46.0-1\t\tfalse\n" +
            "@@app\tgimp-other.desktop\tGIMP 2\tgimp\t2.10.36-3\t\tfalse\n" +
            "@@app\thtop.desktop\thtop\thtop\t3.3.0-4\t\ttrue\n" +
            "@@app\tbroken.desktop\tBroken\t\t\t\tfalse\n"
        val apps = DistroScripts.parseInstalled(output)
        assertEquals(listOf("gimp", "gnome-text-editor", "htop"), apps.map { it.packageName })
        assertEquals("GIMP", apps[0].name)
        assertEquals("/usr/share/icons/hicolor/128x128/apps/gimp.png", apps[0].iconPath)
        assertNull(apps[1].iconPath)
        assertEquals("org.gnome.TextEditor", apps[1].flathubId)
        assertTrue(apps[2].isTerminal)
    }

    @Test
    fun readsAppStreamLookups() {
        val found = DistroScripts.parseLookup("@@found\torg.gimp.GIMP\tgimp\n@@found\tbad id\tx\n@@found\torg.kde.krita\tkrita\n")
        assertEquals(mapOf("org.gimp.GIMP" to "gimp", "org.kde.krita" to "krita"), found)
    }

    @Test
    fun scriptsQuoteWhatTheyAreGiven() {
        val search = DistroScripts.search(PackageManager.APT, "photo editor")
        assertTrue(search.script.contains("'photo editor'"))
        assertTrue(DistroScripts.install(PackageManager.PACMAN, "gimp").isRoot)
        assertTrue(DistroScripts.remove(PackageManager.DNF, "gimp").script.contains("dnf -y remove 'gimp'"))
        assertTrue(DistroScripts.open("gimp.desktop").script.contains("/usr/share/applications/gimp.desktop"))
    }

    @Test
    fun readsAptProgressAndTheCommitPoint() {
        val downloading = "dlstatus:1:50.0000:Retrieving file 1 of 2\r\n"
        assertEquals(0.25f, DistroProgress.parse(PackageManager.APT, downloading)!!, 0.001f)
        assertFalse(DistroProgress.isCommitted(PackageManager.APT, downloading))
        val unpacking = downloading + "pmstatus:gimp:50.0000:Unpacking gimp\r\n"
        assertEquals(0.75f, DistroProgress.parse(PackageManager.APT, unpacking)!!, 0.001f)
        assertTrue(DistroProgress.isCommitted(PackageManager.APT, unpacking))
    }

    @Test
    fun readsPacmanAndDnfProgress() {
        assertEquals(0.5f, DistroProgress.parse(PackageManager.PACMAN, "(1/2) installing gimp   [######] 100%\r")!!, 0.001f)
        assertTrue(DistroProgress.isCommitted(PackageManager.PACMAN, ":: Processing package changes...\n"))
        assertFalse(DistroProgress.isCommitted(PackageManager.DNF, "[1/3] gimp-3.0.4 100% |  10 MiB/s\n"))
        assertTrue(DistroProgress.isCommitted(PackageManager.DNF, "Running transaction\n"))
    }
}
