package org.lineageos.pcterminal.store

import android.graphics.BitmapFactory
import android.graphics.Color as AndroidColor
import android.system.Os
import android.util.LruCache
import androidx.compose.runtime.Composable
import androidx.compose.runtime.State
import androidx.compose.runtime.produceState
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asAndroidBitmap
import androidx.compose.ui.graphics.asImageBitmap
import java.io.FileInputStream
import java.net.HttpURLConnection
import java.net.URL
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.lineageos.pcterminal.DaemonConnection
import org.lineageos.pcterminal.core.valueOrNull

/**
 * Icons and screenshots from Flathub's media server, and the distro apps' icons from inside a container (pc-containerd's
 * `icon`, by a key [containerKey] makes), decoded once and kept while the store is open.
 */
object RemoteImages {
    private const val CONTAINER_SCHEME = "pc-container:"
    private const val TIMEOUT_MS = 20_000
    private const val MAX_BYTES = 8 * 1024 * 1024
    private const val CACHE_BYTES = 48 * 1024 * 1024

    private val cache = object : LruCache<String, ImageBitmap>(CACHE_BYTES) {
        override fun sizeOf(key: String, value: ImageBitmap): Int = value.width * value.height * 4
    }

    /** A key for [load] that reads the PNG at [path] inside [container]. */
    fun containerKey(container: String, path: String): String = "$CONTAINER_SCHEME$container:$path"

    /** [maxSide] caps the decoded size: icons need little, screenshots more. */
    fun load(url: String, maxSide: Int): ImageBitmap? = cache.get(url) ?: runCatching { fetch(url, maxSide) }.getOrNull()?.also { cache.put(url, it) }

    fun peek(url: String): ImageBitmap? = cache.get(url)

    private fun fetch(url: String, maxSide: Int): ImageBitmap? {
        val bytes = (if (url.startsWith(CONTAINER_SCHEME)) readFromContainer(url) else download(url)) ?: return null
        return decode(bytes, maxSide)
    }

    private fun download(url: String): ByteArray? {
        val connection = URL(url).openConnection() as HttpURLConnection
        connection.connectTimeout = TIMEOUT_MS
        connection.readTimeout = TIMEOUT_MS
        return try {
            if (connection.responseCode != HttpURLConnection.HTTP_OK) return null
            connection.inputStream.use { it.readNBytes(MAX_BYTES) }
        } finally {
            connection.disconnect()
        }
    }

    // The daemon opens the file inside the container's root and passes the fd; the stream does not own it.
    private fun readFromContainer(key: String): ByteArray? {
        val container = key.removePrefix(CONTAINER_SCHEME).substringBefore(':')
        val path = key.removePrefix(CONTAINER_SCHEME).substringAfter(':')
        val fd = DaemonConnection.withClient { it.icon(container, path) }.valueOrNull() ?: return null
        return try {
            FileInputStream(fd).readNBytes(MAX_BYTES)
        } finally {
            runCatching { Os.close(fd) }
        }
    }

    private fun decode(bytes: ByteArray, maxSide: Int): ImageBitmap? {
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
        var sample = 1
        while (maxOf(bounds.outWidth, bounds.outHeight) / (sample * 2) >= maxSide) sample *= 2
        val options = BitmapFactory.Options().apply { inSampleSize = sample }
        return BitmapFactory.decodeByteArray(bytes, 0, bytes.size, options)?.asImageBitmap()
    }

    /**
     * The icon's main color, for the background of a featured app: the average of its opaque, not grey pixels on a
     * coarse grid (an icon is mostly its brand color), or null when it has none.
     */
    fun findAccent(image: ImageBitmap): Color? {
        val bitmap = image.asAndroidBitmap()
        val step = maxOf(1, maxOf(bitmap.width, bitmap.height) / ACCENT_GRID)
        val hsv = FloatArray(3)
        val picked = (0 until bitmap.height step step).flatMap { y -> (0 until bitmap.width step step).map { x -> bitmap.getPixel(x, y) } }
            .filter { pixel ->
                AndroidColor.colorToHSV(pixel, hsv)
                AndroidColor.alpha(pixel) > OPAQUE && hsv[1] > MIN_SATURATION && hsv[2] > MIN_VALUE
            }
        if (picked.isEmpty()) return null
        return Color(
            red = picked.sumOf { AndroidColor.red(it) } / picked.size / 255f,
            green = picked.sumOf { AndroidColor.green(it) } / picked.size / 255f,
            blue = picked.sumOf { AndroidColor.blue(it) } / picked.size / 255f,
        )
    }

    private const val ACCENT_GRID = 24
    private const val OPAQUE = 200
    private const val MIN_SATURATION = 0.25f
    private const val MIN_VALUE = 0.2f
}

/** The image at [url] once it is loaded; null while it loads, when it fails, or without a url. */
@Composable
fun rememberRemoteImage(url: String?, maxSide: Int): State<ImageBitmap?> =
    produceState(url?.let(RemoteImages::peek), url) {
        if (url != null && value == null) value = withContext(Dispatchers.IO) { RemoteImages.load(url, maxSide) }
    }
