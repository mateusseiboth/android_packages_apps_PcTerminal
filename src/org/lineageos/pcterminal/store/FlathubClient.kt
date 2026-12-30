package org.lineageos.pcterminal.store

import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap
import org.lineageos.pcterminal.core.flatpak.Flathub
import org.lineageos.pcterminal.core.flatpak.StoreDetails
import org.lineageos.pcterminal.core.flatpak.StoreList
import org.lineageos.pcterminal.core.flatpak.StorePage
import org.lineageos.pcterminal.core.flatpak.StoreSize

/** One request to Flathub: a GET, or a POST of [body]. */
data class FlathubRequest(val url: String, val body: String? = null)

/** A whole list of Explore (or a shelf of its home): one of Flathub's lists, a category, or a search. */
sealed interface FeedSource {
    fun buildRequest(page: Int, locale: String): FlathubRequest

    data class Listed(val list: StoreList) : FeedSource {
        override fun buildRequest(page: Int, locale: String) = FlathubRequest(Flathub.buildListUrl(list, page, locale))
    }

    data class Category(val category: String) : FeedSource {
        override fun buildRequest(page: Int, locale: String) = FlathubRequest(Flathub.buildCategoryUrl(category, page, locale))
    }

    data class Search(val query: String) : FeedSource {
        override fun buildRequest(page: Int, locale: String) =
            FlathubRequest(Flathub.buildSearchUrl(locale), Flathub.buildSearchBody(query, page))
    }
}

/** Flathub's API over HTTPS (core/flatpak/Flathub.kt has the URLs and the parsing). Blocks; throws IOException. */
object FlathubClient {
    private const val TIMEOUT_MS = 30_000

    fun fetchPage(source: FeedSource, page: Int): StorePage =
        Flathub.parsePage(send(source.buildRequest(page, locale()))) ?: throw IOException("not a list")

    fun fetchDetails(appId: String): StoreDetails =
        Flathub.parseDetails(get(Flathub.buildDetailsUrl(appId, locale()))) ?: throw IOException("not an app")

    fun fetchSize(appId: String): StoreSize? = runCatching { Flathub.parseSize(get(Flathub.buildSizeUrl(appId))) }.getOrNull()

    private val firstScreenshots = ConcurrentHashMap<String, String>()

    /** An app's first screenshot, for the featured carousel; kept while the store runs. Null when it has none. */
    fun fetchFirstScreenshot(appId: String): String? = firstScreenshots[appId]
        ?: runCatching { fetchDetails(appId).screenshots.firstOrNull() }.getOrNull()?.also { firstScreenshots[appId] = it }

    /** Flathub names translations as glibc does: pt_BR. */
    private fun locale(): String = Locale.getDefault().let { listOf(it.language, it.country).filter(String::isNotEmpty).joinToString("_") }

    private fun get(url: String): String = send(FlathubRequest(url))

    private fun send(request: FlathubRequest): String {
        val connection = open(request.url, isPost = request.body != null)
        request.body?.let { body -> connection.outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) } }
        return read(connection)
    }

    private fun read(connection: HttpURLConnection): String {
        try {
            if (connection.responseCode != HttpURLConnection.HTTP_OK) throw IOException("HTTP ${connection.responseCode}")
            return connection.inputStream.use { it.readBytes().toString(Charsets.UTF_8) }
        } finally {
            connection.disconnect()
        }
    }

    private fun open(url: String, isPost: Boolean = false): HttpURLConnection {
        val connection = URL(url).openConnection() as HttpURLConnection
        connection.connectTimeout = TIMEOUT_MS
        connection.readTimeout = TIMEOUT_MS
        connection.setRequestProperty("Accept", "application/json")
        if (isPost) {
            connection.requestMethod = "POST"
            connection.doOutput = true
            connection.setRequestProperty("Content-Type", "application/json")
        }
        return connection
    }
}
