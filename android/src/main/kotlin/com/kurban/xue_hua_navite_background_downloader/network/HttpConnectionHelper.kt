package com.kurban.xue_hua_navite_background_downloader.network

import com.kurban.xue_hua_navite_background_downloader.worker.WorkerControl
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL

/**
 * HTTP 连接构建、安全重定向与 `If-Range`/`Content-Range` 解析工具类。
 *
 * Helper for HTTP connections, safe redirect handling, and `If-Range` / `Content-Range` parsing.
 */
internal class HttpConnectionHelper(
    private val defaultUserAgent: String,
    private val connectTimeoutProvider: () -> Int,
    private val readTimeoutProvider: () -> Int,
    private val userAgentProvider: () -> String?
) {
    /**
     * 按 RFC 9110 §13.1.5 选择合法的 `If-Range` 验证器：仅发送强 ETag（排除 `W/` 弱 ETag）或 `Last-Modified`。
     */
    fun selectIfRangeValidator(eTag: String?, lastModified: String?): String? {
        val trimmedETag = eTag?.trim()
        if (!trimmedETag.isNullOrEmpty() && !isWeakETag(trimmedETag)) {
            return trimmedETag
        }
        return lastModified?.trim()?.takeIf { it.isNotEmpty() }
    }

    fun isWeakETag(eTag: String?): Boolean {
        val trimmed = eTag?.trim() ?: return false
        return trimmed.startsWith("W/", ignoreCase = true)
    }

    fun openWithRedirects(
        urlString: String,
        method: String,
        headers: Map<String, String>,
        extraHeaders: Map<String, String>,
        postBody: String?,
        control: WorkerControl,
        maxRedirects: Int = 5
    ): HttpURLConnection {
        var currentUrl = urlString
        var currentMethod = method.uppercase()
        var currentBody = postBody
        var redirects = 0
        var stripSensitiveHeaders = false
        var stripBodyHeaders = false

        while (true) {
            val parsedUrl = URL(currentUrl)
            val scheme = parsedUrl.protocol.lowercase()
            if (scheme != "http" && scheme != "https") {
                throw IOException("Unsupported URL scheme: ${parsedUrl.protocol}")
            }

            val conn = parsedUrl.openConnection() as HttpURLConnection
            conn.instanceFollowRedirects = false
            conn.connectTimeout = connectTimeoutProvider()
            conn.readTimeout = readTimeoutProvider()
            conn.requestMethod = currentMethod
            conn.setRequestProperty("Accept-Encoding", "identity")
            conn.setRequestProperty("User-Agent", userAgentProvider() ?: defaultUserAgent)

            for ((k, v) in headers) {
                if (stripSensitiveHeaders && isSensitiveHeader(k)) continue
                if (stripBodyHeaders && isBodyHeader(k)) continue
                conn.setRequestProperty(k, v)
            }
            for ((k, v) in extraHeaders) {
                if (stripSensitiveHeaders && isSensitiveHeader(k)) continue
                if (stripBodyHeaders && isBodyHeader(k)) continue
                conn.setRequestProperty(k, v)
            }

            control.registerConnection(conn)

            val status = try {
                if (currentMethod == "POST" && currentBody != null) {
                    conn.doOutput = true
                    conn.outputStream.use { out ->
                        out.write(currentBody.toByteArray(Charsets.UTF_8))
                    }
                }
                conn.responseCode
            } catch (t: Throwable) {
                control.unregisterConnection(conn)
                runCatching { conn.disconnect() }
                throw t
            }

            if (status in listOf(301, 302, 303, 307, 308)) {
                val location = conn.getHeaderField("Location")
                if (!location.isNullOrEmpty() && redirects < maxRedirects) {
                    val nextUrl = try {
                        URL(parsedUrl, location)
                    } catch (t: Throwable) {
                        control.unregisterConnection(conn)
                        runCatching { conn.disconnect() }
                        throw t
                    }
                    if (!isSameOrigin(parsedUrl, nextUrl)) {
                        stripSensitiveHeaders = true
                    }
                    control.unregisterConnection(conn)
                    runCatching { conn.disconnect() }
                    currentUrl = nextUrl.toString()
                    if (status == 303 || ((status == 301 || status == 302) && currentMethod == "POST")) {
                        currentMethod = "GET"
                        currentBody = null
                        stripBodyHeaders = true
                    }
                    redirects++
                    continue
                }
            }
            return conn
        }
    }

    fun parseTotalFromContentRange(contentRange: String?): Long {
        if (contentRange.isNullOrBlank()) return -1L
        val slash = contentRange.lastIndexOf('/')
        if (slash < 0 || slash + 1 >= contentRange.length) return -1L
        val totalStr = contentRange.substring(slash + 1).trim()
        if (totalStr == "*") return -1L
        return totalStr.toLongOrNull() ?: -1L
    }

    fun parseContentRange(contentRange: String?): Triple<Long, Long, Long>? {
        if (contentRange.isNullOrBlank()) return null
        val trimmed = contentRange.trim()
        if (!trimmed.startsWith("bytes ", ignoreCase = true)) return null
        val body = trimmed.substring(6).trim()
        val slash = body.indexOf('/')
        if (slash <= 0 || slash + 1 >= body.length) return null
        val rangePart = body.substring(0, slash).trim()
        val totalPart = body.substring(slash + 1).trim()
        val dash = rangePart.indexOf('-')
        if (dash <= 0 || dash + 1 >= rangePart.length) return null
        val start = rangePart.substring(0, dash).trim().toLongOrNull() ?: return null
        val end = rangePart.substring(dash + 1).trim().toLongOrNull() ?: return null
        val total = if (totalPart == "*") -1L else (totalPart.toLongOrNull() ?: return null)
        return Triple(start, end, total)
    }

    private fun isSensitiveHeader(name: String): Boolean {
        return name.equals("Authorization", ignoreCase = true) ||
            name.equals("Cookie", ignoreCase = true) ||
            name.equals("Proxy-Authorization", ignoreCase = true)
    }

    private fun isBodyHeader(name: String): Boolean {
        return name.equals("Content-Type", ignoreCase = true) ||
            name.equals("Content-Length", ignoreCase = true)
    }

    private fun isSameOrigin(a: URL, b: URL): Boolean {
        val schemeA = a.protocol.lowercase()
        val schemeB = b.protocol.lowercase()
        val hostA = a.host.lowercase()
        val hostB = b.host.lowercase()
        val portA = if (a.port > 0) a.port else defaultPort(schemeA)
        val portB = if (b.port > 0) b.port else defaultPort(schemeB)
        return schemeA == schemeB && hostA == hostB && portA == portB
    }

    private fun defaultPort(scheme: String): Int = when (scheme) {
        "http" -> 80
        "https" -> 443
        else -> -1
    }
}
