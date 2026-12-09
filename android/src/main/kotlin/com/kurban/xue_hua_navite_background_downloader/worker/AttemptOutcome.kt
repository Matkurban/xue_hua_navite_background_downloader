package com.kurban.xue_hua_navite_background_downloader.worker

/**
 * 单次下载尝试结果模型。
 *
 * Outcome of a single download attempt.
 */
internal data class AttemptOutcome(
    val completed: Boolean,
    val recoverable: Boolean = true,
    val errorCode: String? = null,
    val errorMessage: String? = null,
    val httpStatus: Int? = null
)
