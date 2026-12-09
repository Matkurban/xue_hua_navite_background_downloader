package com.kurban.xue_hua_navite_background_downloader.worker

import java.net.HttpURLConnection

/**
 * 服务端探测结果模型。
 *
 * Result returned by multipart server probing.
 */
internal data class ProbeResult(
    val action: ProbeAction,
    val totalBytes: Long = -1L,
    val eTag: String? = null,
    val lastModified: String? = null,
    val mimeType: String? = null,
    val reusableConnection: HttpURLConnection? = null,
    val holdsConnectionPermit: Boolean = false,
    val recoverable: Boolean = true,
    val errorCode: String? = null,
    val errorMessage: String? = null,
    val httpStatus: Int? = null
)
