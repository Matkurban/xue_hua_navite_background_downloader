package com.kurban.xue_hua_navite_background_downloader.storage

import com.kurban.xue_hua_navite_background_downloader.models.SidecarMetadata
import org.json.JSONObject
import java.io.File
import java.util.UUID
import java.util.concurrent.ConcurrentHashMap

/**
 * `.part.meta` 分片断点元数据读写存储。
 *
 * Atomic, per-path serialized reader/writer for `.part.meta` multipart sidecar metadata files.
 */
internal class SidecarMetadataStore {
    private val pathLocks = ConcurrentHashMap<String, Any>()

    private fun lockFor(savePath: String): Any =
        pathLocks.computeIfAbsent(savePath) { Any() }

    fun getSidecarMetaFile(savePath: String): File = File("$savePath.part.meta")

    fun deleteSidecarFiles(savePath: String) {
        synchronized(lockFor(savePath)) {
            val metaFile = getSidecarMetaFile(savePath)
            runCatching { metaFile.delete() }
            runCatching { File("${metaFile.absolutePath}.tmp").delete() }
            val parent = metaFile.parentFile
            val prefix = "${metaFile.name}."
            if (parent != null && parent.isDirectory) {
                parent.listFiles()?.forEach { candidate ->
                    if (candidate.name.startsWith(prefix) && candidate.name.endsWith(".tmp")) {
                        runCatching { candidate.delete() }
                    }
                }
            }
        }
    }

    fun writeSidecarMetadata(savePath: String, metadata: SidecarMetadata) {
        synchronized(lockFor(savePath)) {
            var tmpFile: File? = null
            try {
                val metaFile = getSidecarMetaFile(savePath)
                metaFile.parentFile?.mkdirs()
                val uniqueTmp = File("${metaFile.absolutePath}.${UUID.randomUUID()}.tmp")
                tmpFile = uniqueTmp
                uniqueTmp.writeText(metadata.toJson().toString(), Charsets.UTF_8)
                if (!uniqueTmp.renameTo(metaFile)) {
                    uniqueTmp.copyTo(metaFile, overwrite = true)
                    uniqueTmp.delete()
                }
            } catch (_: Throwable) {
                tmpFile?.let { runCatching { it.delete() } }
            }
        }
    }

    fun readSidecarMetadata(savePath: String): SidecarMetadata? {
        synchronized(lockFor(savePath)) {
            return try {
                val metaFile = getSidecarMetaFile(savePath)
                if (!metaFile.exists()) return null
                val content = metaFile.readText(Charsets.UTF_8)
                val obj = JSONObject(content)
                SidecarMetadata.fromJson(obj)
            } catch (_: Throwable) {
                null
            }
        }
    }
}
