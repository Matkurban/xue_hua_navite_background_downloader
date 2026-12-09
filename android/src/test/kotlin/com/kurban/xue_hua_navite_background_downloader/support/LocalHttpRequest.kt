package com.kurban.xue_hua_navite_background_downloader.support

import java.io.OutputStream

/**
 * 轻量级本地 HTTP 请求与响应写入辅助类。
 *
 * Lightweight local HTTP request and response writer helper for JVM unit tests.
 */
internal class LocalHttpRequest(
    val method: String,
    val path: String,
    val headers: Map<String, String>,
    private val out: OutputStream
) {
    fun sendResponse(
        statusCode: Int,
        statusText: String,
        headers: Map<String, String>,
        contentLength: Long,
        bodyWriter: ((OutputStream) -> Unit)? = null
    ) {
        val sb = StringBuilder()
        sb.append("HTTP/1.1 ").append(statusCode).append(' ').append(statusText).append("\r\n")
        sb.append("Connection: close\r\n")
        if (contentLength >= 0L) {
            sb.append("Content-Length: ").append(contentLength).append("\r\n")
        }
        for ((k, v) in headers) {
            sb.append(k).append(": ").append(v).append("\r\n")
        }
        sb.append("\r\n")
        out.write(sb.toString().toByteArray(Charsets.ISO_8859_1))
        out.flush()
        bodyWriter?.invoke(out)
        out.flush()
    }
}
