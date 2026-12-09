package com.kurban.xue_hua_navite_background_downloader.models

import org.json.JSONObject
import kotlin.math.max

/**
 * 单个下载分片的运行时与持久化状态记录。
 *
 * Runtime and persisted state record for an individual download chunk.
 */
internal data class ChunkRecord(
    val index: Int,
    val startByte: Long,
    val endByte: Long,
    @Volatile var downloadedBytes: Long = 0L,
    @Volatile var status: String = "pending",
    @Volatile var retryCount: Int = 0
) {
    val totalBytes: Long
        get() = if (endByte >= startByte) (endByte - startByte + 1L) else 0L

    val isCompleted: Boolean
        get() = status == "completed" || (totalBytes > 0L && downloadedBytes >= totalBytes)

    fun toMap(): Map<String, Any> = mapOf(
        "index" to index,
        "startByte" to startByte,
        "endByte" to endByte,
        "downloadedBytes" to downloadedBytes,
        "status" to status,
        "retryCount" to retryCount
    )

    fun toJson(): JSONObject = JSONObject().apply {
        put("index", index)
        put("startByte", startByte)
        put("endByte", endByte)
        put("downloadedBytes", downloadedBytes)
        put("status", status)
        put("retryCount", retryCount)
    }

    companion object {
        fun fromJson(obj: JSONObject): ChunkRecord = ChunkRecord(
            index = obj.optInt("index", 0),
            startByte = obj.optLong("startByte", 0L),
            endByte = obj.optLong("endByte", -1L),
            downloadedBytes = max(0L, obj.optLong("downloadedBytes", 0L)),
            status = obj.optString("status", "pending"),
            retryCount = max(0, obj.optInt("retryCount", 0))
        )
    }
}
