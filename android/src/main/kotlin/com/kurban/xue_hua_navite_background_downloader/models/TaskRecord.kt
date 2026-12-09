package com.kurban.xue_hua_navite_background_downloader.models

import org.json.JSONArray
import org.json.JSONObject
import kotlin.math.max

/**
 * 完整下载任务的内存与持久化记录。
 *
 * Full in-memory and persisted record of a download task.
 */
internal data class TaskRecord(
    val taskId: String,
    val url: String,
    val saveDirectory: String,
    var fileName: String,
    var savePath: String,
    var status: String,
    val group: String,
    val priority: String,
    val conflictResolution: String,
    val method: String,
    val postBody: String?,
    var downloadedBytes: Long,
    var totalBytes: Long,
    var progress: Double,
    var bytesPerSecond: Double,
    var estimatedRemainingMs: Long,
    var retryCount: Int,
    val maxRetries: Int,
    var supportsResume: Boolean,
    val allowPause: Boolean,
    val requiresUnmeteredNetwork: Boolean,
    val expectedChecksum: String?,
    val checksumAlgorithm: String,
    var computedChecksum: String?,
    var mimeType: String?,
    var eTag: String?,
    var lastModified: String?,
    var error: ErrorRecord?,
    val createdAtMs: Long,
    var updatedAtMs: Long,
    var completedAtMs: Long?,
    val headers: Map<String, String>,
    val metadata: Map<String, String>,
    val notificationConfig: NotificationConfigRecord,
    val multipartConfig: MultipartConfigRecord? = null,
    val maxBytesPerSecond: Long? = null,
    val retryBaseDelayMs: Long? = null,
    val expectedFileSize: Long? = null,
    var isMultipart: Boolean = false,
    var chunkCount: Int = 1,
    var activeChunkCount: Int = 0,
    val chunks: MutableList<ChunkRecord> = mutableListOf()
) {
    fun toMap(): Map<String, Any?> = mapOf(
        "taskId" to taskId,
        "url" to url,
        "saveDirectory" to saveDirectory,
        "fileName" to fileName,
        "savePath" to savePath,
        "status" to status,
        "group" to group,
        "priority" to priority,
        "conflictResolution" to conflictResolution,
        "downloadedBytes" to downloadedBytes,
        "totalBytes" to totalBytes,
        "progress" to progress,
        "bytesPerSecond" to bytesPerSecond,
        "estimatedRemainingMs" to estimatedRemainingMs,
        "retryCount" to retryCount,
        "maxRetries" to maxRetries,
        "supportsResume" to supportsResume,
        "requiresUnmeteredNetwork" to requiresUnmeteredNetwork,
        "expectedChecksum" to expectedChecksum,
        "checksumAlgorithm" to checksumAlgorithm,
        "computedChecksum" to computedChecksum,
        "mimeType" to mimeType,
        "eTag" to eTag,
        "error" to error?.toMap(),
        "createdAtMs" to createdAtMs,
        "updatedAtMs" to updatedAtMs,
        "completedAtMs" to completedAtMs,
        "headers" to headers,
        "metadata" to metadata,
        "notificationConfig" to notificationConfig.toMap(),
        "isMultipart" to isMultipart,
        "chunkCount" to chunkCount,
        "activeChunkCount" to activeChunkCount,
        "chunks" to chunks.map { it.toMap() }
    )

    fun toJson(): JSONObject = JSONObject().apply {
        put("taskId", taskId)
        put("url", url)
        put("saveDirectory", saveDirectory)
        put("fileName", fileName)
        put("savePath", savePath)
        put("status", status)
        put("group", group)
        put("priority", priority)
        put("conflictResolution", conflictResolution)
        put("method", method)
        if (postBody != null) put("postBody", postBody)
        put("downloadedBytes", downloadedBytes)
        put("totalBytes", totalBytes)
        put("progress", progress)
        put("retryCount", retryCount)
        put("maxRetries", maxRetries)
        put("supportsResume", supportsResume)
        put("allowPause", allowPause)
        put("requiresUnmeteredNetwork", requiresUnmeteredNetwork)
        if (expectedChecksum != null) put("expectedChecksum", expectedChecksum)
        put("checksumAlgorithm", checksumAlgorithm)
        if (computedChecksum != null) put("computedChecksum", computedChecksum)
        if (mimeType != null) put("mimeType", mimeType)
        if (eTag != null) put("eTag", eTag)
        if (lastModified != null) put("lastModified", lastModified)
        if (error != null) put("error", error!!.toJson())
        put("createdAtMs", createdAtMs)
        put("updatedAtMs", updatedAtMs)
        if (completedAtMs != null) put("completedAtMs", completedAtMs!!)
        put("headers", JSONObject(headers))
        put("metadata", JSONObject(metadata))
        put("notificationConfig", notificationConfig.toJson())
        if (multipartConfig != null) put("multipartConfig", multipartConfig.toJson())
        if (maxBytesPerSecond != null) put("maxBytesPerSecond", maxBytesPerSecond)
        if (retryBaseDelayMs != null) put("retryBaseDelayMs", retryBaseDelayMs)
        if (expectedFileSize != null) put("expectedFileSize", expectedFileSize)
        put("isMultipart", isMultipart)
        put("chunkCount", chunkCount)
        val chunkArr = JSONArray()
        for (c in chunks) chunkArr.put(c.toJson())
        put("chunks", chunkArr)
    }

    companion object {
        fun fromJson(obj: JSONObject): TaskRecord {
            val headersObj = obj.optJSONObject("headers")
            val headers = mutableMapOf<String, String>()
            headersObj?.keys()?.forEach { k ->
                headers[k] = headersObj.optString(k, "")
            }
            val metaObj = obj.optJSONObject("metadata")
            val metadata = mutableMapOf<String, String>()
            metaObj?.keys()?.forEach { k ->
                metadata[k] = metaObj.optString(k, "")
            }
            val chunkArr = obj.optJSONArray("chunks")
            val parsedChunks = mutableListOf<ChunkRecord>()
            if (chunkArr != null) {
                for (i in 0 until chunkArr.length()) {
                    val cObj = chunkArr.optJSONObject(i) ?: continue
                    val c = ChunkRecord.fromJson(cObj)
                    if (c.status == "running") c.status = "paused"
                    parsedChunks.add(c)
                }
            }

            return TaskRecord(
                taskId = obj.optString("taskId"),
                url = obj.optString("url"),
                saveDirectory = obj.optString("saveDirectory"),
                fileName = obj.optString("fileName"),
                savePath = obj.optString("savePath"),
                status = obj.optString("status", "paused"),
                group = obj.optString("group", "default"),
                priority = obj.optString("priority", "normal"),
                conflictResolution = obj.optString("conflictResolution", "overwrite"),
                method = obj.optString("method", "GET"),
                postBody = obj.optString("postBody", "").takeIf { it.isNotEmpty() },
                downloadedBytes = max(0L, obj.optLong("downloadedBytes", 0L)),
                totalBytes = obj.optLong("totalBytes", -1L),
                progress = obj.optDouble("progress", 0.0),
                bytesPerSecond = 0.0,
                estimatedRemainingMs = -1L,
                retryCount = obj.optInt("retryCount", 0),
                maxRetries = obj.optInt("maxRetries", 2),
                supportsResume = obj.optBoolean("supportsResume", true),
                allowPause = obj.optBoolean("allowPause", true),
                requiresUnmeteredNetwork = obj.optBoolean("requiresUnmeteredNetwork", false),
                expectedChecksum = obj.optString("expectedChecksum", "").takeIf { it.isNotEmpty() },
                checksumAlgorithm = obj.optString("checksumAlgorithm", "sha256"),
                computedChecksum = obj.optString("computedChecksum", "").takeIf { it.isNotEmpty() },
                mimeType = obj.optString("mimeType", "").takeIf { it.isNotEmpty() },
                eTag = obj.optString("eTag", "").takeIf { it.isNotEmpty() },
                lastModified = obj.optString("lastModified", "").takeIf { it.isNotEmpty() },
                error = ErrorRecord.fromJson(obj.optJSONObject("error")),
                createdAtMs = obj.optLong("createdAtMs", System.currentTimeMillis()),
                updatedAtMs = obj.optLong("updatedAtMs", System.currentTimeMillis()),
                completedAtMs = if (obj.has("completedAtMs")) obj.optLong("completedAtMs") else null,
                headers = headers,
                metadata = metadata,
                notificationConfig = NotificationConfigRecord.fromJson(obj.optJSONObject("notificationConfig")),
                multipartConfig = MultipartConfigRecord.fromJson(obj.optJSONObject("multipartConfig")),
                maxBytesPerSecond = if (obj.has("maxBytesPerSecond")) obj.optLong("maxBytesPerSecond") else null,
                retryBaseDelayMs = if (obj.has("retryBaseDelayMs")) obj.optLong("retryBaseDelayMs") else null,
                expectedFileSize = if (obj.has("expectedFileSize")) obj.optLong("expectedFileSize") else null,
                isMultipart = obj.optBoolean("isMultipart", false),
                chunkCount = obj.optInt("chunkCount", if (parsedChunks.isNotEmpty()) parsedChunks.size else 1),
                activeChunkCount = 0,
                chunks = parsedChunks
            )
        }
    }
}
