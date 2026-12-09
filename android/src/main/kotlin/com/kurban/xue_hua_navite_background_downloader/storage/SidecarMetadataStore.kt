package com.kurban.xue_hua_navite_background_downloader.storage

import com.kurban.xue_hua_navite_background_downloader.models.SidecarMetadata
import org.json.JSONObject
import java.io.File

/**
 * `.part.meta` 分片断点元数据读写存储。
 *
 * Atomic reader/writer for `.part.meta` multipart sidecar metadata files.
 */
internal class SidecarMetadataStore {
    fun getSidecarMetaFile(savePath: String): File = File("$savePath.part.meta")

    fun deleteSidecarFiles(savePath: String) {
        val metaFile = getSidecarMetaFile(savePath)
        runCatching { metaFile.delete() }
        runCatching { File("${metaFile.absolutePath}.tmp").delete() }
    }

    fun writeSidecarMetadata(savePath: String, metadata: SidecarMetadata) {
        try {
            val metaFile = getSidecarMetaFile(savePath)
            metaFile.parentFile?.mkdirs()
            val tmpFile = File("${metaFile.absolutePath}.tmp")
            tmpFile.writeText(metadata.toJson().toString(), Charsets.UTF_8)
            if (!tmpFile.renameTo(metaFile)) {
                tmpFile.copyTo(metaFile, overwrite = true)
                tmpFile.delete()
            }
        } catch (_: Throwable) {
            // Sidecar metadata flush failures are non-fatal.
        }
    }

    fun readSidecarMetadata(savePath: String): SidecarMetadata? {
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
