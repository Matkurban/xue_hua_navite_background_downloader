package com.kurban.xue_hua_navite_background_downloader.models

import org.json.JSONArray
import org.json.JSONObject

/**
 * `.part.meta` Sidecar 分片元数据持久化结构。
 *
 * Sidecar `.part.meta` structure storing chunk ranges and checkpoints for safe resumption.
 */
internal data class SidecarMetadata(
    val version: Int,
    val url: String,
    val totalBytes: Long,
    val eTag: String?,
    val lastModified: String?,
    val chunks: List<ChunkRecord>
) {
    /**
     * 校验元数据是否与目标 URL 匹配、分片序号连续且区间严格覆盖 `[0, totalBytes - 1]`。
     */
    fun isValidFor(expectedUrl: String): Boolean {
        if (url != expectedUrl || totalBytes <= 0L || chunks.isEmpty()) return false
        var expectedStart = 0L
        for (i in chunks.indices) {
            val c = chunks[i]
            if (c.index != i) return false
            if (c.startByte != expectedStart || c.endByte < c.startByte) return false
            if (c.downloadedBytes < 0L || c.downloadedBytes > c.totalBytes) return false
            expectedStart = c.endByte + 1L
        }
        return expectedStart == totalBytes
    }

    fun toJson(): JSONObject = JSONObject().apply {
        put("version", version)
        put("url", url)
        put("totalBytes", totalBytes)
        if (eTag != null) put("eTag", eTag)
        if (lastModified != null) put("lastModified", lastModified)
        val arr = JSONArray()
        for (c in chunks) arr.put(c.toJson())
        put("chunks", arr)
    }

    companion object {
        fun fromJson(obj: JSONObject): SidecarMetadata {
            val arr = obj.optJSONArray("chunks")
            val parsed = mutableListOf<ChunkRecord>()
            if (arr != null) {
                for (i in 0 until arr.length()) {
                    val cObj = arr.optJSONObject(i) ?: continue
                    parsed.add(ChunkRecord.fromJson(cObj))
                }
            }
            return SidecarMetadata(
                version = obj.optInt("version", 1),
                url = obj.optString("url", ""),
                totalBytes = obj.optLong("totalBytes", -1L),
                eTag = obj.optString("eTag", "").takeIf { it.isNotEmpty() },
                lastModified = obj.optString("lastModified", "").takeIf { it.isNotEmpty() },
                chunks = parsed
            )
        }
    }
}
