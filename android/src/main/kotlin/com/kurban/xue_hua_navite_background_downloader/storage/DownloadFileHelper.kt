package com.kurban.xue_hua_navite_background_downloader.storage

import android.content.Context
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.os.StatFs
import java.io.File
import java.io.FileInputStream
import java.io.IOException
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.security.MessageDigest

/**
 * 下载目录解析、文件名安全清理、唯一路径冲突消解、磁盘空间检查与文件哈希计算工具。
 *
 * File helper for download directory resolution, safe filename sanitization, unique-name
 * conflict resolution, disk space checks, atomic finalization, and checksum computation.
 */
internal class DownloadFileHelper(
    private val contextProvider: () -> Context,
    private val sdkIntProvider: () -> Int
) {
    fun getDefaultDownloadDirectory(): File {
        val ctx = contextProvider()
        val ext = ctx.getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS)
        val dir = ext ?: File(ctx.filesDir, "downloads")
        if (!dir.exists()) {
            dir.mkdirs()
        }
        return dir
    }

    /**
     * 清理文件名中的非法字符、控制字符（`< 0x20` / `0x7F`），并拒绝 `"."` / `".."` 目录穿越。
     */
    fun sanitizeFileName(name: String): String {
        val sb = StringBuilder(name.length)
        for (ch in name) {
            val code = ch.code
            if (code < 0x20 || code == 0x7F) {
                continue
            }
            if (ch == '\\' || ch == '/' || ch == ':' || ch == '*' ||
                ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|'
            ) {
                sb.append('_')
            } else {
                sb.append(ch)
            }
        }
        val cleaned = sb.toString().trim()
        if (cleaned.isEmpty() || cleaned == "." || cleaned == "..") {
            return "download_${System.currentTimeMillis()}.bin"
        }
        return cleaned
    }

    fun inferFileNameFromUrl(url: String): String {
        return try {
            val uri = Uri.parse(url)
            val seg = uri.lastPathSegment
            if (!seg.isNullOrBlank()) {
                sanitizeFileName(seg)
            } else {
                "download_${System.currentTimeMillis()}.bin"
            }
        } catch (_: Exception) {
            "download_${System.currentTimeMillis()}.bin"
        }
    }

    /**
     * 解析目标文件路径；对 `uniqueName` 策略同时检查成品文件、`.part`、`.part.meta` 及在途任务占用路径，
     * 并断言规范化路径严格位于 [dir] 之内。
     */
    fun resolveDestinationFile(
        dir: File,
        fileName: String,
        conflictResolution: String,
        reservedPaths: Set<String> = emptySet()
    ): File {
        val safeName = sanitizeFileName(fileName)
        val initial = ensureInsideDirectory(dir, File(dir, safeName))
        if (conflictResolution != "uniqueName") {
            return initial
        }
        if (!isPathOccupied(initial, reservedPaths)) {
            return initial
        }

        val dotIdx = safeName.lastIndexOf('.')
        val base = if (dotIdx > 0) safeName.substring(0, dotIdx) else safeName
        val ext = if (dotIdx > 0) safeName.substring(dotIdx) else ""
        var counter = 1
        while (true) {
            val candidate = ensureInsideDirectory(dir, File(dir, "$base ($counter)$ext"))
            if (!isPathOccupied(candidate, reservedPaths)) {
                return candidate
            }
            counter++
        }
    }

    private fun isPathOccupied(candidate: File, reservedPaths: Set<String>): Boolean {
        val absPath = candidate.absolutePath
        if (candidate.exists()) return true
        if (File("$absPath.part").exists()) return true
        if (File("$absPath.part.meta").exists()) return true
        if (reservedPaths.contains(absPath)) return true
        val canonical = runCatching { candidate.canonicalPath }.getOrNull()
        if (canonical != null && reservedPaths.contains(canonical)) return true
        return false
    }

    private fun ensureInsideDirectory(dir: File, candidate: File): File {
        val dirCanonical = runCatching { dir.canonicalFile }.getOrElse { dir.absoluteFile }
        val candCanonical = runCatching { candidate.canonicalFile }.getOrElse { candidate.absoluteFile }
        val dirPath = dirCanonical.path
        val candPath = candCanonical.path
        val prefix = if (dirPath.endsWith(File.separator)) dirPath else "$dirPath${File.separator}"
        if (!candPath.startsWith(prefix)) {
            return File(dir, "download_${System.currentTimeMillis()}.bin")
        }
        return candidate
    }

    fun hasEnoughDiskSpace(directory: File, requiredBytes: Long): Boolean {
        if (requiredBytes <= 0L) return true
        return try {
            var target: File? = directory
            while (target != null && !target.exists()) {
                target = target.parentFile
            }
            val statDir = target ?: return true
            val stat = StatFs(statDir.absolutePath)
            stat.availableBytes >= requiredBytes
        } catch (_: Throwable) {
            true
        }
    }

    /**
     * 将已完成的 `.part` 文件安全原子移动至目标路径，避免失败时误删既有目标文件。
     */
    fun movePartFileToDestination(partFile: File, destFile: File) {
        destFile.parentFile?.mkdirs()
        if (sdkIntProvider() >= Build.VERSION_CODES.O) {
            try {
                Files.move(
                    partFile.toPath(),
                    destFile.toPath(),
                    StandardCopyOption.ATOMIC_MOVE,
                    StandardCopyOption.REPLACE_EXISTING
                )
                return
            } catch (_: Throwable) {
                try {
                    Files.move(
                        partFile.toPath(),
                        destFile.toPath(),
                        StandardCopyOption.REPLACE_EXISTING
                    )
                    return
                } catch (_: Throwable) {
                    // Fall through to rename/copy fallback below.
                }
            }
        }

        if (!destFile.exists() && partFile.renameTo(destFile)) {
            return
        }

        val staged = File("${destFile.absolutePath}.commit.${System.nanoTime()}")
        try {
            partFile.copyTo(staged, overwrite = true)
            if (destFile.exists()) {
                val backup = File("${destFile.absolutePath}.bak.${System.nanoTime()}")
                if (destFile.renameTo(backup)) {
                    if (staged.renameTo(destFile)) {
                        runCatching { backup.delete() }
                        runCatching { partFile.delete() }
                        return
                    } else {
                        runCatching { backup.renameTo(destFile) }
                    }
                }
            } else if (staged.renameTo(destFile)) {
                runCatching { partFile.delete() }
                return
            }
            partFile.copyTo(destFile, overwrite = true)
            runCatching { partFile.delete() }
        } catch (e: Throwable) {
            throw IOException("Failed to finalize file to ${destFile.absolutePath}: ${e.message}", e)
        } finally {
            runCatching { staged.delete() }
        }
    }

    fun computeFileHash(file: File, algorithm: String): String {
        val digestName = when (algorithm.lowercase()) {
            "md5" -> "MD5"
            "sha256" -> "SHA-256"
            else -> "SHA-256"
        }
        val digest = MessageDigest.getInstance(digestName)
        FileInputStream(file).use { input ->
            val buffer = ByteArray(64 * 1024)
            while (true) {
                val read = input.read(buffer)
                if (read == -1) break
                digest.update(buffer, 0, read)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it) }
    }
}
