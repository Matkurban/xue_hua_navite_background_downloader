package com.kurban.xue_hua_navite_background_downloader.worker

/**
 * 单分片执行结果模型。
 *
 * Execution outcome of a single chunk download worker.
 */
internal data class ChunkOutcome(
    val completed: Boolean,
    val remoteChanged: Boolean = false,
    val recoverable: Boolean = true,
    val errorCode: String? = null,
    val errorMessage: String? = null,
    val httpStatus: Int? = null
) {
    fun toAttemptOutcome(): AttemptOutcome = AttemptOutcome(
        completed = completed,
        recoverable = recoverable,
        errorCode = errorCode,
        errorMessage = errorMessage,
        httpStatus = httpStatus
    )
}
