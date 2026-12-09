package com.kurban.xue_hua_navite_background_downloader.models

import org.json.JSONObject

/**
 * 多线程分片下载配置记录。
 *
 * Multipart chunked download configuration record.
 */
internal data class MultipartConfigRecord(
    val enabled: Boolean = true,
    val threadsPerTask: Int = 3,
    val minFileSizeBytes: Long = 2L * 1024L * 1024L,
    val minChunkSizeBytes: Long = 512L * 1024L,
    val maxChunkSizeBytes: Long = 0L,
    val probeStrategy: String = "rangeGet",
    val chunkMaxRetries: Int = 3,
    val retryBaseDelayMs: Long = 500L,
    val retryMaxDelayMs: Long = 5000L,
    val fallbackToSingleStream: Boolean = true,
    val validateRangeConsistency: Boolean = true,
    val preallocateFile: Boolean = true
) {
    fun toJson(): JSONObject = JSONObject().apply {
        put("enabled", enabled)
        put("threadsPerTask", threadsPerTask)
        put("minFileSizeBytes", minFileSizeBytes)
        put("minChunkSizeBytes", minChunkSizeBytes)
        put("maxChunkSizeBytes", maxChunkSizeBytes)
        put("probeStrategy", probeStrategy)
        put("chunkMaxRetries", chunkMaxRetries)
        put("retryBaseDelayMs", retryBaseDelayMs)
        put("retryMaxDelayMs", retryMaxDelayMs)
        put("fallbackToSingleStream", fallbackToSingleStream)
        put("validateRangeConsistency", validateRangeConsistency)
        put("preallocateFile", preallocateFile)
    }

    companion object {
        fun fromMap(map: Map<*, *>?): MultipartConfigRecord {
            if (map == null) return MultipartConfigRecord()
            val baseDelay = ((map["retryBaseDelayMs"] as? Number)?.toLong() ?: 500L).coerceAtLeast(100L)
            val maxDelay = ((map["retryMaxDelayMs"] as? Number)?.toLong() ?: 5000L).coerceAtLeast(baseDelay)
            return MultipartConfigRecord(
                enabled = map["enabled"] as? Boolean ?: true,
                threadsPerTask = ((map["threadsPerTask"] as? Number)?.toInt() ?: 3).coerceIn(1, 16),
                minFileSizeBytes = ((map["minFileSizeBytes"] as? Number)?.toLong() ?: (2L * 1024L * 1024L)).coerceAtLeast(0L),
                minChunkSizeBytes = ((map["minChunkSizeBytes"] as? Number)?.toLong() ?: (512L * 1024L)).coerceAtLeast(1L),
                maxChunkSizeBytes = ((map["maxChunkSizeBytes"] as? Number)?.toLong() ?: 0L).coerceAtLeast(0L),
                probeStrategy = map["probeStrategy"] as? String ?: "rangeGet",
                chunkMaxRetries = ((map["chunkMaxRetries"] as? Number)?.toInt() ?: 3).coerceAtLeast(0),
                retryBaseDelayMs = baseDelay,
                retryMaxDelayMs = maxDelay,
                fallbackToSingleStream = map["fallbackToSingleStream"] as? Boolean ?: true,
                validateRangeConsistency = map["validateRangeConsistency"] as? Boolean ?: true,
                preallocateFile = map["preallocateFile"] as? Boolean ?: true
            )
        }

        fun fromJson(obj: JSONObject?): MultipartConfigRecord? {
            if (obj == null) return null
            val baseDelay = obj.optLong("retryBaseDelayMs", 500L).coerceAtLeast(100L)
            val maxDelay = obj.optLong("retryMaxDelayMs", 5000L).coerceAtLeast(baseDelay)
            return MultipartConfigRecord(
                enabled = obj.optBoolean("enabled", true),
                threadsPerTask = obj.optInt("threadsPerTask", 3).coerceIn(1, 16),
                minFileSizeBytes = obj.optLong("minFileSizeBytes", 2L * 1024L * 1024L).coerceAtLeast(0L),
                minChunkSizeBytes = obj.optLong("minChunkSizeBytes", 512L * 1024L).coerceAtLeast(1L),
                maxChunkSizeBytes = obj.optLong("maxChunkSizeBytes", 0L).coerceAtLeast(0L),
                probeStrategy = obj.optString("probeStrategy", "rangeGet"),
                chunkMaxRetries = obj.optInt("chunkMaxRetries", 3).coerceAtLeast(0),
                retryBaseDelayMs = baseDelay,
                retryMaxDelayMs = maxDelay,
                fallbackToSingleStream = obj.optBoolean("fallbackToSingleStream", true),
                validateRangeConsistency = obj.optBoolean("validateRangeConsistency", true),
                preallocateFile = obj.optBoolean("preallocateFile", true)
            )
        }
    }
}
