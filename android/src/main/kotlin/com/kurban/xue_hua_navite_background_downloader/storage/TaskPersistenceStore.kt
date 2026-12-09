package com.kurban.xue_hua_navite_background_downloader.storage

import android.content.Context
import com.kurban.xue_hua_navite_background_downloader.models.TaskRecord
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/**
 * 任务表 JSON 持久化存储。
 *
 * JSON persistence store for download task records.
 */
internal class TaskPersistenceStore(
    private val contextProvider: () -> Context,
    private val sidecarStore: SidecarMetadataStore
) {
    private val persistLock = Any()

    fun getPersistenceFile(): File {
        return File(contextProvider().filesDir, "xue_hua_downloader_tasks.json")
    }

    fun persistTasks(records: Collection<TaskRecord>) {
        synchronized(persistLock) {
            try {
                val root = JSONObject()
                val arr = JSONArray()
                for (record in records) {
                    val json = synchronized(record) { record.toJson() }
                    arr.put(json)
                }
                root.put("tasks", arr)
                val target = getPersistenceFile()
                target.parentFile?.mkdirs()
                val tmp = File(target.parentFile, "${target.name}.tmp")
                tmp.writeText(root.toString(), Charsets.UTF_8)
                if (!tmp.renameTo(target)) {
                    tmp.copyTo(target, overwrite = true)
                    tmp.delete()
                }
            } catch (_: Exception) {
                // Ignore persistence errors to keep download execution resilient.
            }
        }
    }

    fun loadTasks(): List<TaskRecord> {
        synchronized(persistLock) {
            val file = getPersistenceFile()
            if (!file.exists()) return emptyList()
            return try {
                val root = JSONObject(file.readText(Charsets.UTF_8))
                val arr = root.optJSONArray("tasks") ?: return emptyList()
                val result = mutableListOf<TaskRecord>()
                for (i in 0 until arr.length()) {
                    val obj = arr.optJSONObject(i) ?: continue
                    val record = TaskRecord.fromJson(obj)
                    if (record.taskId.isNotEmpty() && record.url.isNotEmpty()) {
                        result.add(record)
                    }
                }
                result
            } catch (_: Exception) {
                emptyList()
            }
        }
    }

    fun syncDownloadedBytesFromDiskLocked(record: TaskRecord) {
        val partFile = File("${record.savePath}.part")
        val sidecar = sidecarStore.readSidecarMetadata(record.savePath)
        if (sidecar != null && sidecar.isValidFor(record.url) && partFile.exists()) {
            val sum = sidecar.chunks.sumOf { it.downloadedBytes }
            record.isMultipart = sidecar.chunks.size >= 2
            record.chunkCount = sidecar.chunks.size
            record.activeChunkCount = 0
            record.chunks.clear()
            record.chunks.addAll(sidecar.chunks.map { c ->
                c.copy(status = if (c.status == "running") "paused" else c.status)
            })
            record.downloadedBytes = sum
            if (sidecar.totalBytes > 0L) {
                record.totalBytes = sidecar.totalBytes
                record.progress = (sum.toDouble() / sidecar.totalBytes.toDouble()).coerceIn(0.0, 1.0)
            }
            if (sidecar.eTag != null) record.eTag = sidecar.eTag
            if (sidecar.lastModified != null) record.lastModified = sidecar.lastModified
            return
        }

        val partLen = if (partFile.exists()) partFile.length() else 0L
        if (partLen > 0L) {
            record.downloadedBytes = partLen
            if (record.totalBytes > 0L) {
                record.progress = (partLen.toDouble() / record.totalBytes.toDouble()).coerceIn(0.0, 1.0)
            }
        }
    }
}
