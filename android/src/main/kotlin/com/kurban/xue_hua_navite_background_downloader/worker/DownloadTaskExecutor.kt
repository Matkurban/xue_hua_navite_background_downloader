package com.kurban.xue_hua_navite_background_downloader.worker

import com.kurban.xue_hua_navite_background_downloader.models.ChunkRecord
import com.kurban.xue_hua_navite_background_downloader.models.ErrorRecord
import com.kurban.xue_hua_navite_background_downloader.models.MultipartConfigRecord
import com.kurban.xue_hua_navite_background_downloader.models.SidecarMetadata
import com.kurban.xue_hua_navite_background_downloader.models.TaskRecord
import com.kurban.xue_hua_navite_background_downloader.network.BandwidthLimiter
import com.kurban.xue_hua_navite_background_downloader.network.ConnectionPermitPool
import com.kurban.xue_hua_navite_background_downloader.network.HttpConnectionHelper
import com.kurban.xue_hua_navite_background_downloader.network.NetworkConstraintChecker
import com.kurban.xue_hua_navite_background_downloader.notification.DownloadNotificationManager
import com.kurban.xue_hua_navite_background_downloader.storage.DownloadFileHelper
import com.kurban.xue_hua_navite_background_downloader.storage.SidecarMetadataStore
import java.io.BufferedInputStream
import java.io.File
import java.io.RandomAccessFile
import java.net.HttpURLConnection
import java.nio.ByteBuffer
import java.nio.channels.FileChannel
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.CountDownLatch
import java.util.concurrent.ExecutorService
import java.util.concurrent.Future
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong
import kotlin.math.max
import kotlin.math.min

/**
 * 后台下载任务执行引擎，负责单流与多线程分片下载、探测、重试、校验与落盘。
 *
 * Download execution engine handling single-stream and multipart chunked downloads,
 * server probing, retries, verification, and atomic finalization.
 */
internal class DownloadTaskExecutor(
    private val tasks: ConcurrentHashMap<String, TaskRecord>,
    private val connectionPool: ConnectionPermitPool,
    private val globalBandwidthLimiter: BandwidthLimiter,
    private val httpHelper: HttpConnectionHelper,
    private val networkChecker: NetworkConstraintChecker,
    private val fileHelper: DownloadFileHelper,
    private val sidecarStore: SidecarMetadataStore,
    private val notificationManager: DownloadNotificationManager,
    private val workerPoolProvider: () -> ExecutorService,
    private val detachedProvider: () -> Boolean,
    private val multipartConfigProvider: () -> MultipartConfigRecord,
    private val progressIntervalProvider: () -> Long,
    private val bufferSizeProvider: () -> Int,
    private val checkDiskSpaceProvider: () -> Boolean,
    private val maxRedirectsProvider: () -> Int,
    private val onTaskUpdate: (TaskRecord) -> Unit,
    private val onPersist: () -> Unit,
    private val onFinishWorker: (TaskRecord) -> Unit
) {
    fun executeDownload(record: TaskRecord, control: WorkerControl) {
        try {
            if (control.isStopped()) return

            // 检查目标文件冲突（skip 策略直接完成）
            val destFile = File(record.savePath)
            if (record.conflictResolution == "skip" && destFile.exists()) {
                val size = destFile.length()
                synchronized(record) {
                    record.status = "completed"
                    record.downloadedBytes = size
                    record.totalBytes = size
                    record.progress = 1.0
                    record.bytesPerSecond = 0.0
                    record.estimatedRemainingMs = 0L
                    record.completedAtMs = System.currentTimeMillis()
                    record.updatedAtMs = System.currentTimeMillis()
                    record.error = null
                }
                onPersist()
                onTaskUpdate(record)
                notificationManager.updateTaskNotification(record)
                return
            }

            if (record.requiresUnmeteredNetwork && !networkChecker.isUnmeteredNetworkAvailable()) {
                failTask(
                    record = record,
                    code = "network_constraint",
                    message = "Task requires an unmetered (Wi-Fi/Ethernet) network",
                    httpStatusCode = null,
                    recoverable = true
                )
                return
            }

            var attempt = synchronized(record) { record.retryCount }
            val maxRetries = record.maxRetries
            while (!control.isStopped()) {
                val outcome = performDownloadAttempt(record, control)
                if (control.isStopped()) {
                    return
                }
                if (outcome.completed) {
                    return
                }
                if (!outcome.recoverable || attempt >= maxRetries) {
                    failTask(
                        record = record,
                        code = outcome.errorCode ?: "download_failed",
                        message = outcome.errorMessage ?: "Download failed",
                        httpStatusCode = outcome.httpStatus,
                        recoverable = outcome.recoverable
                    )
                    return
                }

                attempt++
                synchronized(record) {
                    record.retryCount = attempt
                    record.updatedAtMs = System.currentTimeMillis()
                }
                onPersist()
                onTaskUpdate(record)

                val baseDelay = (record.retryBaseDelayMs ?: 1000L).coerceAtLeast(100L)
                val shift = (attempt - 1).coerceIn(0, 6)
                val backoffMs = min(30_000L, baseDelay * (1L shl shift))
                if (!sleepInterruptibly(backoffMs, control)) {
                    return
                }
            }
        } finally {
            if (control.shouldDeletePartialOnExit()) {
                runCatching { File("${record.savePath}.part").delete() }
                sidecarStore.deleteSidecarFiles(record.savePath)
            }
            control.markExited()
            onFinishWorker(record)
        }
    }

    fun planChunks(totalBytes: Long, config: MultipartConfigRecord): List<ChunkRecord> {
        if (totalBytes <= 0L || config.threadsPerTask <= 1) {
            return emptyList()
        }
        val minChunk = config.minChunkSizeBytes.coerceAtLeast(1L)
        val maxBySize = (totalBytes / minChunk).toInt().coerceAtLeast(1)
        var chunkCount = min(config.threadsPerTask, maxBySize)
        if (config.maxChunkSizeBytes > 0L) {
            val minNeeded = ((totalBytes + config.maxChunkSizeBytes - 1L) / config.maxChunkSizeBytes).toInt()
            chunkCount = max(chunkCount, minNeeded).coerceAtMost(256)
        }
        if (chunkCount <= 1) {
            return emptyList()
        }

        val chunks = mutableListOf<ChunkRecord>()
        val baseSize = totalBytes / chunkCount
        val remainder = totalBytes % chunkCount
        var offset = 0L
        for (i in 0 until chunkCount) {
            val len = baseSize + if (i < remainder) 1L else 0L
            val end = offset + len - 1L
            chunks.add(ChunkRecord(index = i, startByte = offset, endByte = end))
            offset = end + 1L
        }
        return chunks
    }

    private fun performDownloadAttempt(
        record: TaskRecord,
        control: WorkerControl
    ): AttemptOutcome {
        val mp = record.multipartConfig ?: multipartConfigProvider()
        val isGetMethod = record.method.equals("GET", ignoreCase = true)
        val canTryMultipart = mp.enabled && mp.threadsPerTask > 1 && isGetMethod

        if (!canTryMultipart) {
            return performSingleStreamAttempt(record, control, existingConnection = null)
        }

        val partFile = File("${record.savePath}.part")
        val existingSidecar = sidecarStore.readSidecarMetadata(record.savePath)
        if (existingSidecar != null &&
            existingSidecar.isValidFor(record.url) &&
            partFile.exists()
        ) {
            return executeMultipartWithState(
                record = record,
                control = control,
                mp = mp,
                initialState = existingSidecar,
                allowResetOnChange = true
            )
        }

        // 无有效 sidecar 时先探测服务端
        val probe = probeServerForMultipart(record, control, mp)
        if (control.isStopped()) {
            if (probe.reusableConnection != null) {
                control.unregisterConnection(probe.reusableConnection)
                runCatching { probe.reusableConnection.disconnect() }
            }
            if (probe.holdsConnectionPermit) {
                connectionPool.release()
            }
            return AttemptOutcome(completed = false, recoverable = true)
        }

        return when (probe.action) {
            ProbeAction.USE_MULTIPART -> {
                val planned = planChunks(probe.totalBytes, mp)
                if (planned.size < 2) {
                    performSingleStreamAttempt(record, control, existingConnection = null)
                } else {
                    val state = SidecarMetadata(
                        version = 1,
                        url = record.url,
                        totalBytes = probe.totalBytes,
                        eTag = probe.eTag,
                        lastModified = probe.lastModified,
                        chunks = planned
                    )
                    synchronized(record) {
                        record.mimeType = probe.mimeType ?: record.mimeType
                    }
                    executeMultipartWithState(
                        record = record,
                        control = control,
                        mp = mp,
                        initialState = state,
                        allowResetOnChange = true
                    )
                }
            }
            ProbeAction.REUSE_SINGLE_STREAM -> {
                performSingleStreamAttempt(
                    record = record,
                    control = control,
                    existingConnection = probe.reusableConnection,
                    alreadyHoldsPermit = probe.holdsConnectionPermit
                )
            }
            ProbeAction.FALLBACK_SINGLE_STREAM -> {
                performSingleStreamAttempt(record, control, existingConnection = null)
            }
            ProbeAction.FAIL -> {
                AttemptOutcome(
                    completed = false,
                    recoverable = probe.recoverable,
                    errorCode = probe.errorCode ?: "multipart_not_supported",
                    errorMessage = probe.errorMessage ?: "Server does not support multipart range downloads",
                    httpStatus = probe.httpStatus
                )
            }
        }
    }

    private fun probeServerForMultipart(
        record: TaskRecord,
        control: WorkerControl,
        mp: MultipartConfigRecord
    ): ProbeResult {
        return when (mp.probeStrategy) {
            "head" -> probeViaHead(record, control, mp)
            "headThenRange" -> {
                val headResult = probeViaHead(record, control, mp)
                if (headResult.action == ProbeAction.USE_MULTIPART ||
                    headResult.action == ProbeAction.FAIL ||
                    control.isStopped()
                ) {
                    headResult
                } else {
                    probeViaRangeGet(record, control, mp)
                }
            }
            else -> probeViaRangeGet(record, control, mp)
        }
    }

    private fun probeViaHead(
        record: TaskRecord,
        control: WorkerControl,
        mp: MultipartConfigRecord
    ): ProbeResult {
        if (!connectionPool.acquire(control, detachedProvider)) {
            return ProbeResult(action = ProbeAction.FAIL, recoverable = true)
        }
        var conn: HttpURLConnection? = null
        try {
            conn = httpHelper.openWithRedirects(
                urlString = record.url,
                method = "HEAD",
                headers = record.headers,
                extraHeaders = emptyMap(),
                postBody = null,
                control = control,
                maxRedirects = maxRedirectsProvider()
            )
            if (control.isStopped()) {
                return ProbeResult(action = ProbeAction.FAIL, recoverable = true)
            }
            val status = conn.responseCode
            if (status !in 200..299) {
                if (status == 405 || status == 501) {
                    return if (mp.fallbackToSingleStream) {
                        ProbeResult(action = ProbeAction.FALLBACK_SINGLE_STREAM)
                    } else {
                        ProbeResult(
                            action = ProbeAction.FAIL,
                            recoverable = false,
                            errorCode = "multipart_not_supported",
                            errorMessage = "HEAD probe returned HTTP $status",
                            httpStatus = status
                        )
                    }
                }
                val recoverable = status == 408 || status == 429 || status in 500..599
                return ProbeResult(
                    action = ProbeAction.FAIL,
                    recoverable = recoverable,
                    errorCode = "http_error",
                    errorMessage = "HTTP $status ${conn.responseMessage ?: ""}".trim(),
                    httpStatus = status
                )
            }
            val acceptRanges = conn.getHeaderField("Accept-Ranges")
            val supportsRange = acceptRanges?.contains("bytes", ignoreCase = true) == true
            val contentLength = conn.contentLengthLong
            val eTag = conn.getHeaderField("ETag")
            val lastModified = conn.getHeaderField("Last-Modified")
            val mimeType = conn.contentType

            if (supportsRange && contentLength >= mp.minFileSizeBytes && contentLength > 0L) {
                return ProbeResult(
                    action = ProbeAction.USE_MULTIPART,
                    totalBytes = contentLength,
                    eTag = eTag,
                    lastModified = lastModified,
                    mimeType = mimeType
                )
            }
            if (contentLength in 0L until mp.minFileSizeBytes) {
                return ProbeResult(action = ProbeAction.FALLBACK_SINGLE_STREAM)
            }
            return if (mp.fallbackToSingleStream) {
                ProbeResult(action = ProbeAction.FALLBACK_SINGLE_STREAM)
            } else {
                ProbeResult(
                    action = ProbeAction.FAIL,
                    recoverable = false,
                    errorCode = "multipart_not_supported",
                    errorMessage = "Server does not advertise Accept-Ranges: bytes or valid Content-Length"
                )
            }
        } catch (e: Exception) {
            if (control.isStopped()) {
                return ProbeResult(action = ProbeAction.FAIL, recoverable = true)
            }
            return ProbeResult(
                action = ProbeAction.FAIL,
                recoverable = true,
                errorCode = "network_error",
                errorMessage = e.message ?: e.javaClass.simpleName
            )
        } finally {
            if (conn != null) {
                control.unregisterConnection(conn)
                runCatching { conn.disconnect() }
            }
            connectionPool.release()
        }
    }

    private fun probeViaRangeGet(
        record: TaskRecord,
        control: WorkerControl,
        mp: MultipartConfigRecord
    ): ProbeResult {
        if (!connectionPool.acquire(control, detachedProvider)) {
            return ProbeResult(action = ProbeAction.FAIL, recoverable = true)
        }
        var conn: HttpURLConnection? = null
        var transferredOwnership = false
        try {
            conn = httpHelper.openWithRedirects(
                urlString = record.url,
                method = "GET",
                headers = record.headers,
                extraHeaders = mapOf("Range" to "bytes=0-0"),
                postBody = null,
                control = control,
                maxRedirects = maxRedirectsProvider()
            )
            if (control.isStopped()) {
                return ProbeResult(action = ProbeAction.FAIL, recoverable = true)
            }
            val status = conn.responseCode
            val eTag = conn.getHeaderField("ETag")
            val lastModified = conn.getHeaderField("Last-Modified")
            val mimeType = conn.contentType

            if (status == HttpURLConnection.HTTP_PARTIAL) {
                val totalBytes = httpHelper.parseTotalFromContentRange(conn.getHeaderField("Content-Range"))
                if (totalBytes >= mp.minFileSizeBytes && totalBytes > 0L) {
                    return ProbeResult(
                        action = ProbeAction.USE_MULTIPART,
                        totalBytes = totalBytes,
                        eTag = eTag,
                        lastModified = lastModified,
                        mimeType = mimeType
                    )
                }
                if (totalBytes in 0L until mp.minFileSizeBytes) {
                    return ProbeResult(action = ProbeAction.FALLBACK_SINGLE_STREAM)
                }
                return if (mp.fallbackToSingleStream) {
                    ProbeResult(action = ProbeAction.FALLBACK_SINGLE_STREAM)
                } else {
                    ProbeResult(
                        action = ProbeAction.FAIL,
                        recoverable = false,
                        errorCode = "multipart_not_supported",
                        errorMessage = "Server returned 206 without known total length in Content-Range"
                    )
                }
            }

            if (status == HttpURLConnection.HTTP_OK) {
                val contentLength = conn.contentLengthLong
                if (contentLength in 0L until mp.minFileSizeBytes || mp.fallbackToSingleStream) {
                    transferredOwnership = true
                    return ProbeResult(
                        action = ProbeAction.REUSE_SINGLE_STREAM,
                        totalBytes = contentLength,
                        eTag = eTag,
                        lastModified = lastModified,
                        mimeType = mimeType,
                        reusableConnection = conn,
                        holdsConnectionPermit = true
                    )
                }
                return ProbeResult(
                    action = ProbeAction.FAIL,
                    recoverable = false,
                    errorCode = "multipart_not_supported",
                    errorMessage = "Server ignored Range header and returned HTTP 200",
                    httpStatus = status
                )
            }

            if (status == 416) {
                return ProbeResult(action = ProbeAction.FALLBACK_SINGLE_STREAM)
            }

            val recoverable = status == 408 || status == 429 || status in 500..599
            return ProbeResult(
                action = ProbeAction.FAIL,
                recoverable = recoverable,
                errorCode = "http_error",
                errorMessage = "HTTP $status ${conn.responseMessage ?: ""}".trim(),
                httpStatus = status
            )
        } catch (e: Exception) {
            if (control.isStopped()) {
                return ProbeResult(action = ProbeAction.FAIL, recoverable = true)
            }
            return ProbeResult(
                action = ProbeAction.FAIL,
                recoverable = true,
                errorCode = "network_error",
                errorMessage = e.message ?: e.javaClass.simpleName
            )
        } finally {
            if (!transferredOwnership) {
                if (conn != null) {
                    control.unregisterConnection(conn)
                    runCatching { conn.disconnect() }
                }
                connectionPool.release()
            }
        }
    }

    private fun executeMultipartWithState(
        record: TaskRecord,
        control: WorkerControl,
        mp: MultipartConfigRecord,
        initialState: SidecarMetadata,
        allowResetOnChange: Boolean
    ): AttemptOutcome {
        val partFile = File("${record.savePath}.part")
        partFile.parentFile?.mkdirs()

        val totalBytes = initialState.totalBytes
        if (checkDiskSpaceProvider() && totalBytes > 0L) {
            val existingLen = if (partFile.exists()) partFile.length() else 0L
            val required = max(0L, totalBytes - existingLen)
            if (!fileHelper.hasEnoughDiskSpace(File(record.saveDirectory), required)) {
                return AttemptOutcome(
                    completed = false,
                    recoverable = false,
                    errorCode = "insufficient_storage",
                    errorMessage = "Insufficient disk space: required $required bytes"
                )
            }
        }

        if (mp.preallocateFile && (!partFile.exists() || partFile.length() < totalBytes)) {
            try {
                RandomAccessFile(partFile, "rw").use { raf ->
                    raf.setLength(totalBytes)
                }
            } catch (e: Exception) {
                return AttemptOutcome(
                    completed = false,
                    recoverable = false,
                    errorCode = "disk_error",
                    errorMessage = "Failed to preallocate file: ${e.message}"
                )
            }
        }

        val chunks = initialState.chunks.map { it.copy() }
        // RFC 9110 §13.1.5: 禁止将弱 ETag 发送至 If-Range
        val validator = httpHelper.selectIfRangeValidator(initialState.eTag, initialState.lastModified)
        val initialDownloaded = chunks.sumOf { it.downloadedBytes }

        synchronized(record) {
            record.isMultipart = true
            record.chunkCount = chunks.size
            record.chunks.clear()
            record.chunks.addAll(chunks.map { it.copy() })
            record.totalBytes = totalBytes
            record.downloadedBytes = initialDownloaded
            record.progress = if (totalBytes > 0L) {
                (initialDownloaded.toDouble() / totalBytes.toDouble()).coerceIn(0.0, 1.0)
            } else {
                0.0
            }
            record.supportsResume = record.allowPause
            record.eTag = initialState.eTag ?: record.eTag
            record.lastModified = initialState.lastModified ?: record.lastModified
            record.updatedAtMs = System.currentTimeMillis()
        }

        val currentState = SidecarMetadata(
            version = 1,
            url = record.url,
            totalBytes = totalBytes,
            eTag = initialState.eTag,
            lastModified = initialState.lastModified,
            chunks = chunks
        )
        sidecarStore.writeSidecarMetadata(record.savePath, currentState)
        onTaskUpdate(record)

        val incompleteQueue = ArrayDeque<ChunkRecord>()
        for (c in chunks) {
            if (!c.isCompleted) {
                if (c.status == "running" || c.status == "failed") {
                    c.status = "pending"
                }
                incompleteQueue.add(c)
            }
        }

        if (incompleteQueue.isNotEmpty()) {
            val workerCount = min(mp.threadsPerTask, incompleteQueue.size)
            val queueMonitor = Any()
            val metaWriteLock = Any()
            val progressLock = Any()
            val totalDownloadedAtomic = AtomicLong(initialDownloaded)
            val activeChunkCounter = AtomicInteger(0)
            val remoteChanged = AtomicBoolean(false)
            val abortMultipart = AtomicBoolean(false)
            val firstError = CopyOnWriteArrayList<AttemptOutcome>()
            val taskLimiter = record.maxBytesPerSecond?.takeIf { it > 0L }?.let { BandwidthLimiter(it) }
            val workersDoneLatch = CountDownLatch(workerCount)

            var lastEmitTime = System.currentTimeMillis()
            var lastEmitBytes = initialDownloaded
            var lastMetaFlushTime = System.currentTimeMillis()
            var lastMetaFlushBytes = initialDownloaded
            var smoothedSpeed = 0.0

            val raf = try {
                RandomAccessFile(partFile, "rw")
            } catch (e: Exception) {
                return AttemptOutcome(
                    completed = false,
                    recoverable = false,
                    errorCode = "disk_error",
                    errorMessage = e.message ?: "Unable to open partial file"
                )
            }

            val subFutures = mutableListOf<Future<*>>()
            var submittedCount = 0
            try {
                val channel = raf.channel

                for (workerIdx in 0 until workerCount) {
                    val future = workerPoolProvider().submit {
                        try {
                            while (!control.isStopped() && !abortMultipart.get()) {
                                val chunk = synchronized(queueMonitor) {
                                    if (incompleteQueue.isEmpty()) null else incompleteQueue.removeFirst()
                                } ?: break

                                activeChunkCounter.incrementAndGet()
                                synchronized(metaWriteLock) {
                                    chunk.status = "running"
                                }
                                synchronized(record) {
                                    record.activeChunkCount = activeChunkCounter.get()
                                }

                                val chunkOutcome = try {
                                    downloadSingleChunk(
                                        record = record,
                                        control = control,
                                        mp = mp,
                                        chunk = chunk,
                                        channel = channel,
                                        expectedTotalBytes = totalBytes,
                                        expectedETag = initialState.eTag,
                                        expectedLastModified = initialState.lastModified,
                                        validator = validator,
                                        taskLimiter = taskLimiter,
                                        abortFlag = abortMultipart,
                                        onBytesWritten = { delta ->
                                            val totalNow = totalDownloadedAtomic.addAndGet(delta)
                                            val now = System.currentTimeMillis()
                                            var shouldEmit = false
                                            var shouldFlushMeta = false
                                            synchronized(progressLock) {
                                                val elapsed = now - lastEmitTime
                                                if (elapsed >= progressIntervalProvider()) {
                                                    val deltaBytes = totalNow - lastEmitBytes
                                                    val instantSpeed = if (elapsed > 0L) {
                                                        (deltaBytes * 1000.0) / elapsed
                                                    } else {
                                                        0.0
                                                    }
                                                    smoothedSpeed = if (smoothedSpeed <= 0.0) {
                                                        instantSpeed
                                                    } else {
                                                        smoothedSpeed * 0.65 + instantSpeed * 0.35
                                                    }
                                                    lastEmitTime = now
                                                    lastEmitBytes = totalNow
                                                    shouldEmit = true
                                                }
                                                if (now - lastMetaFlushTime >= 1000L ||
                                                    totalNow - lastMetaFlushBytes >= 512L * 1024L
                                                ) {
                                                    lastMetaFlushTime = now
                                                    lastMetaFlushBytes = totalNow
                                                    shouldFlushMeta = true
                                                }
                                            }
                                            if (shouldEmit) {
                                                val progress = if (totalBytes > 0L) {
                                                    (totalNow.toDouble() / totalBytes.toDouble()).coerceIn(0.0, 1.0)
                                                } else {
                                                    -1.0
                                                }
                                                val remainingMs = if (totalBytes > totalNow && smoothedSpeed > 1.0) {
                                                    (((totalBytes - totalNow) / smoothedSpeed) * 1000.0).toLong()
                                                } else {
                                                    -1L
                                                }
                                                // 严格避免嵌套锁：先在 metaWriteLock 下快照分片，再更新 record
                                                val chunksSnapshot = synchronized(metaWriteLock) {
                                                    chunks.map { it.copy() }
                                                }
                                                synchronized(record) {
                                                    record.downloadedBytes = totalNow
                                                    record.progress = progress
                                                    record.bytesPerSecond = smoothedSpeed
                                                    record.estimatedRemainingMs = remainingMs
                                                    record.activeChunkCount = activeChunkCounter.get()
                                                    record.chunks.clear()
                                                    record.chunks.addAll(chunksSnapshot)
                                                    record.updatedAtMs = now
                                                }
                                                onTaskUpdate(record)
                                                notificationManager.updateTaskNotification(record)
                                            }
                                            if (shouldFlushMeta && !control.shouldDeletePartialOnExit()) {
                                                val metaSnapshot = synchronized(metaWriteLock) {
                                                    SidecarMetadata(
                                                        version = 1,
                                                        url = record.url,
                                                        totalBytes = totalBytes,
                                                        eTag = initialState.eTag,
                                                        lastModified = initialState.lastModified,
                                                        chunks = chunks.map { it.copy() }
                                                    )
                                                }
                                                if (!control.shouldDeletePartialOnExit()) {
                                                    sidecarStore.writeSidecarMetadata(record.savePath, metaSnapshot)
                                                }
                                            }
                                        }
                                    )
                                } finally {
                                    activeChunkCounter.decrementAndGet()
                                }

                                // 统一无嵌套锁顺序：先在 metaWriteLock 更新分片状态并快照，再释放后更新 record 与写盘
                                val (chunksSnapshot, metaSnapshot) = synchronized(metaWriteLock) {
                                    if (chunkOutcome.remoteChanged) {
                                        remoteChanged.set(true)
                                        abortMultipart.set(true)
                                        control.disconnectActiveConnections()
                                    } else if (chunkOutcome.completed) {
                                        chunk.status = "completed"
                                    } else if (control.isStopped()) {
                                        chunk.status = "paused"
                                    } else {
                                        chunk.status = "failed"
                                        firstError.add(chunkOutcome.toAttemptOutcome())
                                        abortMultipart.set(true)
                                        control.disconnectActiveConnections()
                                    }
                                    val copyList = chunks.map { it.copy() }
                                    val meta = SidecarMetadata(
                                        version = 1,
                                        url = record.url,
                                        totalBytes = totalBytes,
                                        eTag = initialState.eTag,
                                        lastModified = initialState.lastModified,
                                        chunks = copyList
                                    )
                                    copyList to meta
                                }

                                if (!control.shouldDeletePartialOnExit() && !remoteChanged.get()) {
                                    sidecarStore.writeSidecarMetadata(record.savePath, metaSnapshot)
                                }

                                synchronized(record) {
                                    record.activeChunkCount = activeChunkCounter.get()
                                    record.downloadedBytes = totalDownloadedAtomic.get()
                                    record.chunks.clear()
                                    record.chunks.addAll(chunksSnapshot)
                                    record.updatedAtMs = System.currentTimeMillis()
                                }
                            }
                        } finally {
                            workersDoneLatch.countDown()
                        }
                    }
                    submittedCount++
                    control.registerSubFuture(future)
                    subFutures.add(future)
                }

                for (future in subFutures) {
                    runCatching { future.get() }
                    control.unregisterSubFuture(future)
                }
            } finally {
                // 补齐未提交的计数（若 submit 抛异常）
                val unsubmitted = workerCount - submittedCount
                repeat(unsubmitted) { workersDoneLatch.countDown() }

                // 关键修复 (AND-1)：等待所有已启动分片线程完全退出，再关闭 raf 和写/删 sidecar
                var interrupted = false
                val deadlineNs = System.nanoTime() + TimeUnit.SECONDS.toNanos(10L)
                while (workersDoneLatch.count > 0L) {
                    val remainingNs = deadlineNs - System.nanoTime()
                    if (remainingNs <= 0L) break
                    try {
                        if (workersDoneLatch.await(remainingNs, TimeUnit.NANOSECONDS)) {
                            break
                        }
                    } catch (_: InterruptedException) {
                        interrupted = true
                        control.disconnectActiveConnections()
                    }
                }
                if (interrupted) {
                    Thread.currentThread().interrupt()
                }

                for (future in subFutures) {
                    control.unregisterSubFuture(future)
                }

                runCatching { raf.channel.force(false) }
                runCatching { raf.close() }

                if (control.shouldDeletePartialOnExit()) {
                    runCatching { partFile.delete() }
                    sidecarStore.deleteSidecarFiles(record.savePath)
                } else {
                    val isCanceled = synchronized(record) { record.status == "canceled" }
                    val metaToPersist = synchronized(metaWriteLock) {
                        for (c in chunks) {
                            if (c.status == "running") {
                                c.status = if (control.isStopped()) "paused" else "pending"
                            }
                        }
                        if (tasks[record.taskId] === record &&
                            !remoteChanged.get() &&
                            !isCanceled &&
                            partFile.exists()
                        ) {
                            SidecarMetadata(
                                version = 1,
                                url = record.url,
                                totalBytes = totalBytes,
                                eTag = initialState.eTag,
                                lastModified = initialState.lastModified,
                                chunks = chunks.map { it.copy() }
                            )
                        } else {
                            null
                        }
                    }
                    if (metaToPersist != null) {
                        sidecarStore.writeSidecarMetadata(record.savePath, metaToPersist)
                    }
                }
            }

            if (control.isStopped()) {
                return AttemptOutcome(completed = false, recoverable = true)
            }

            if (remoteChanged.get()) {
                runCatching { partFile.delete() }
                sidecarStore.deleteSidecarFiles(record.savePath)
                synchronized(record) {
                    record.downloadedBytes = 0L
                    record.progress = 0.0
                    record.eTag = null
                    record.lastModified = null
                    record.chunks.clear()
                    record.isMultipart = false
                    record.chunkCount = 1
                    record.activeChunkCount = 0
                }
                if (allowResetOnChange) {
                    val freshProbe = probeServerForMultipart(record, control, mp)
                    if (control.isStopped()) {
                        freshProbe.reusableConnection?.disconnect()
                        if (freshProbe.holdsConnectionPermit) connectionPool.release()
                        return AttemptOutcome(completed = false, recoverable = true)
                    }
                    if (freshProbe.action == ProbeAction.USE_MULTIPART) {
                        val newChunks = planChunks(freshProbe.totalBytes, mp)
                        if (newChunks.size >= 2) {
                            return executeMultipartWithState(
                                record = record,
                                control = control,
                                mp = mp,
                                initialState = SidecarMetadata(
                                    version = 1,
                                    url = record.url,
                                    totalBytes = freshProbe.totalBytes,
                                    eTag = freshProbe.eTag,
                                    lastModified = freshProbe.lastModified,
                                    chunks = newChunks
                                ),
                                allowResetOnChange = false
                            )
                        }
                    }
                    if (freshProbe.action == ProbeAction.REUSE_SINGLE_STREAM) {
                        return performSingleStreamAttempt(
                            record = record,
                            control = control,
                            existingConnection = freshProbe.reusableConnection,
                            alreadyHoldsPermit = freshProbe.holdsConnectionPermit
                        )
                    }
                    if (mp.fallbackToSingleStream) {
                        return performSingleStreamAttempt(record, control, existingConnection = null)
                    }
                }
                return AttemptOutcome(
                    completed = false,
                    recoverable = false,
                    errorCode = "etag_mismatch",
                    errorMessage = "Remote file changed during multipart download"
                )
            }

            val err = firstError.firstOrNull()
            if (err != null) {
                return err
            }
        }

        if (control.isStopped()) {
            return AttemptOutcome(completed = false, recoverable = true)
        }

        return finalizeCompletedPartFile(record, partFile, totalBytes)
    }

    private fun downloadSingleChunk(
        record: TaskRecord,
        control: WorkerControl,
        mp: MultipartConfigRecord,
        chunk: ChunkRecord,
        channel: FileChannel,
        expectedTotalBytes: Long,
        expectedETag: String?,
        expectedLastModified: String?,
        validator: String?,
        taskLimiter: BandwidthLimiter?,
        abortFlag: AtomicBoolean,
        onBytesWritten: (Long) -> Unit
    ): ChunkOutcome {
        val chunkTotal = chunk.totalBytes
        var chunkAttempt = 0

        while (!control.isStopped() && !abortFlag.get()) {
            if (chunk.downloadedBytes >= chunkTotal) {
                return ChunkOutcome(completed = true)
            }

            if (!connectionPool.acquire(control, detachedProvider, abortFlag)) {
                return ChunkOutcome(completed = false, recoverable = true)
            }

            var conn: HttpURLConnection? = null
            var shouldRetry = false
            var retryErrorCode = "network_error"
            var retryErrorMessage = "Chunk ${chunk.index} download failed"
            var retryHttpStatus: Int? = null
            var retryRecoverable = true

            try {
                val rangeStart = chunk.startByte + chunk.downloadedBytes
                val rangeEnd = chunk.endByte
                val extraHeaders = mutableMapOf("Range" to "bytes=$rangeStart-$rangeEnd")
                if (mp.validateRangeConsistency && !validator.isNullOrEmpty()) {
                    extraHeaders["If-Range"] = validator
                }

                conn = httpHelper.openWithRedirects(
                    urlString = record.url,
                    method = "GET",
                    headers = record.headers,
                    extraHeaders = extraHeaders,
                    postBody = null,
                    control = control,
                    maxRedirects = maxRedirectsProvider()
                )
                if (control.isStopped() || abortFlag.get()) {
                    return ChunkOutcome(completed = false, recoverable = true)
                }

                val status = conn.responseCode
                if (status == HttpURLConnection.HTTP_OK || status == 412) {
                    return ChunkOutcome(completed = false, remoteChanged = true, httpStatus = status)
                }
                if (status == 416) {
                    return ChunkOutcome(completed = false, remoteChanged = true, httpStatus = status)
                }
                if (status != HttpURLConnection.HTTP_PARTIAL) {
                    val recoverable = status == 408 || status == 429 || status in 500..599
                    shouldRetry = recoverable
                    retryRecoverable = recoverable
                    retryErrorCode = "http_error"
                    retryErrorMessage = "Chunk ${chunk.index} HTTP $status ${conn.responseMessage ?: ""}".trim()
                    retryHttpStatus = status
                } else {
                    if (mp.validateRangeConsistency) {
                        val respETag = conn.getHeaderField("ETag")
                        if (!expectedETag.isNullOrEmpty() && !respETag.isNullOrEmpty() && respETag != expectedETag) {
                            return ChunkOutcome(completed = false, remoteChanged = true, httpStatus = status)
                        }
                        val respLastMod = conn.getHeaderField("Last-Modified")
                        if (expectedETag.isNullOrEmpty() &&
                            !expectedLastModified.isNullOrEmpty() &&
                            !respLastMod.isNullOrEmpty() &&
                            respLastMod != expectedLastModified
                        ) {
                            return ChunkOutcome(completed = false, remoteChanged = true, httpStatus = status)
                        }
                        val contentRange = httpHelper.parseContentRange(conn.getHeaderField("Content-Range"))
                        if (contentRange != null) {
                            val (crStart, crEnd, crTotal) = contentRange
                            if (crStart != rangeStart || crEnd < rangeEnd ||
                                (crTotal > 0L && crTotal != expectedTotalBytes)
                            ) {
                                return ChunkOutcome(completed = false, remoteChanged = true, httpStatus = status)
                            }
                        }
                    }

                    val bufSize = bufferSizeProvider().coerceIn(8192, 1048576)
                    val buffer = ByteArray(bufSize)
                    BufferedInputStream(conn.inputStream, bufSize).use { input ->
                        while (!control.isStopped() && !abortFlag.get()) {
                            val remaining = chunkTotal - chunk.downloadedBytes
                            if (remaining <= 0L) break
                            val maxToRead = min(buffer.size.toLong(), remaining).toInt()
                            val read = input.read(buffer, 0, maxToRead)
                            if (read == -1) break
                            val writeOffset = chunk.startByte + chunk.downloadedBytes
                            writeFullyAtPosition(channel, buffer, read, writeOffset)
                            chunk.downloadedBytes += read
                            onBytesWritten(read.toLong())
                            globalBandwidthLimiter.consume(read.toLong(), control, abortFlag)
                            taskLimiter?.consume(read.toLong(), control, abortFlag)
                        }
                    }

                    if (control.isStopped() || abortFlag.get()) {
                        return ChunkOutcome(completed = false, recoverable = true)
                    }
                    if (chunk.downloadedBytes >= chunkTotal) {
                        return ChunkOutcome(completed = true)
                    }
                    shouldRetry = true
                    retryRecoverable = true
                    retryErrorCode = "premature_eof"
                    retryErrorMessage = "Chunk ${chunk.index} ended prematurely (${chunk.downloadedBytes}/$chunkTotal)"
                }
            } catch (e: Exception) {
                if (control.isStopped() || abortFlag.get()) {
                    return ChunkOutcome(completed = false, recoverable = true)
                }
                shouldRetry = true
                retryRecoverable = true
                retryErrorCode = "network_error"
                retryErrorMessage = "Chunk ${chunk.index}: ${e.message ?: e.javaClass.simpleName}"
            } finally {
                if (conn != null) {
                    control.unregisterConnection(conn)
                    runCatching { conn.disconnect() }
                }
                connectionPool.release()
            }

            if (!shouldRetry || chunkAttempt >= mp.chunkMaxRetries) {
                return ChunkOutcome(
                    completed = false,
                    recoverable = retryRecoverable,
                    errorCode = retryErrorCode,
                    errorMessage = retryErrorMessage,
                    httpStatus = retryHttpStatus
                )
            }

            chunkAttempt++
            chunk.retryCount = chunkAttempt
            val shift = (chunkAttempt - 1).coerceIn(0, 6)
            val delayMs = min(mp.retryMaxDelayMs, mp.retryBaseDelayMs * (1L shl shift))
            if (!sleepInterruptibly(delayMs, control, abortFlag)) {
                return ChunkOutcome(completed = false, recoverable = true)
            }
        }

        return ChunkOutcome(completed = false, recoverable = true)
    }

    private fun writeFullyAtPosition(
        channel: FileChannel,
        buffer: ByteArray,
        length: Int,
        position: Long
    ) {
        val byteBuffer = ByteBuffer.wrap(buffer, 0, length)
        var currentPos = position
        while (byteBuffer.hasRemaining()) {
            val written = channel.write(byteBuffer, currentPos)
            if (written <= 0) {
                throw java.io.IOException("Failed to write bytes to file channel at offset $currentPos")
            }
            currentPos += written
        }
    }

    private fun performSingleStreamAttempt(
        record: TaskRecord,
        control: WorkerControl,
        existingConnection: HttpURLConnection?,
        alreadyHoldsPermit: Boolean = false
    ): AttemptOutcome {
        var connection: HttpURLConnection? = existingConnection
        var holdsPermit = alreadyHoldsPermit
        val partFile = File("${record.savePath}.part")
        try {
            if (!holdsPermit) {
                if (!connectionPool.acquire(control, detachedProvider)) {
                    return AttemptOutcome(completed = false, recoverable = true)
                }
                holdsPermit = true
            }

            if (sidecarStore.getSidecarMetaFile(record.savePath).exists()) {
                runCatching { partFile.delete() }
                sidecarStore.deleteSidecarFiles(record.savePath)
                synchronized(record) {
                    record.eTag = null
                    record.lastModified = null
                }
            }

            val existingOffset = if (existingConnection == null && record.allowPause && partFile.exists()) {
                partFile.length()
            } else {
                0L
            }

            if (connection == null) {
                val extraHeaders = mutableMapOf<String, String>()
                if (existingOffset > 0L) {
                    extraHeaders["Range"] = "bytes=$existingOffset-"
                    val validator = synchronized(record) {
                        httpHelper.selectIfRangeValidator(record.eTag, record.lastModified)
                    }
                    if (validator != null) {
                        extraHeaders["If-Range"] = validator
                    }
                }
                connection = httpHelper.openWithRedirects(
                    urlString = record.url,
                    method = record.method,
                    headers = record.headers,
                    extraHeaders = extraHeaders,
                    postBody = record.postBody,
                    control = control,
                    maxRedirects = maxRedirectsProvider()
                )
            }

            if (control.isStopped()) {
                return AttemptOutcome(completed = false, recoverable = true)
            }

            val status = connection.responseCode
            if (status == 416) {
                runCatching { partFile.delete() }
                sidecarStore.deleteSidecarFiles(record.savePath)
                synchronized(record) {
                    record.downloadedBytes = 0L
                    record.eTag = null
                    record.lastModified = null
                }
                return AttemptOutcome(
                    completed = false,
                    recoverable = true,
                    errorCode = "http_range_error",
                    errorMessage = "HTTP 416 Range Not Satisfiable",
                    httpStatus = status
                )
            }

            if (status !in 200..299) {
                val recoverable = status == 408 || status == 429 || status in 500..599
                return AttemptOutcome(
                    completed = false,
                    recoverable = recoverable,
                    errorCode = "http_error",
                    errorMessage = "HTTP $status ${connection.responseMessage ?: ""}".trim(),
                    httpStatus = status
                )
            }

            val isPartial = status == HttpURLConnection.HTTP_PARTIAL && existingOffset > 0L
            val acceptRanges = connection.getHeaderField("Accept-Ranges")
            val supportsRange = isPartial || acceptRanges?.contains("bytes", ignoreCase = true) == true
            val contentLength = connection.contentLengthLong
            val totalBytes = when {
                isPartial && contentLength > 0 -> existingOffset + contentLength
                contentLength > 0 -> contentLength
                else -> -1L
            }

            if (checkDiskSpaceProvider() && totalBytes > 0L) {
                val existingLen = if (isPartial && partFile.exists()) partFile.length() else 0L
                val required = max(0L, totalBytes - existingLen)
                if (!fileHelper.hasEnoughDiskSpace(File(record.saveDirectory), required)) {
                    return AttemptOutcome(
                        completed = false,
                        recoverable = false,
                        errorCode = "insufficient_storage",
                        errorMessage = "Insufficient disk space: required $required bytes"
                    )
                }
            }

            val startBytes = if (isPartial) existingOffset else 0L
            synchronized(record) {
                record.isMultipart = false
                record.chunkCount = 1
                record.activeChunkCount = 1
                record.chunks.clear()
                record.supportsResume = record.allowPause && supportsRange
                record.totalBytes = totalBytes
                record.downloadedBytes = startBytes
                record.mimeType = connection.contentType
                connection.getHeaderField("ETag")?.let { record.eTag = it }
                connection.getHeaderField("Last-Modified")?.let { record.lastModified = it }
            }

            val taskLimiter = record.maxBytesPerSecond?.takeIf { it > 0L }?.let { BandwidthLimiter(it) }
            val bufSize = bufferSizeProvider().coerceIn(8192, 1048576)
            var currentBytes = startBytes

            partFile.parentFile?.mkdirs()
            RandomAccessFile(partFile, "rw").use { raf ->
                if (isPartial) {
                    raf.seek(existingOffset)
                } else {
                    raf.setLength(0L)
                    raf.seek(0L)
                }

                BufferedInputStream(connection.inputStream, bufSize).use { input ->
                    val buffer = ByteArray(bufSize)
                    var lastEmitTime = System.currentTimeMillis()
                    var lastEmitBytes = currentBytes
                    var smoothedSpeed = 0.0

                    while (!control.isStopped()) {
                        val read = input.read(buffer)
                        if (read == -1) break
                        raf.write(buffer, 0, read)
                        currentBytes += read
                        globalBandwidthLimiter.consume(read.toLong(), control)
                        taskLimiter?.consume(read.toLong(), control)

                        val now = System.currentTimeMillis()
                        val elapsed = now - lastEmitTime
                        if (elapsed >= progressIntervalProvider()) {
                            val deltaBytes = currentBytes - lastEmitBytes
                            val instantSpeed = if (elapsed > 0) (deltaBytes * 1000.0) / elapsed else 0.0
                            smoothedSpeed = if (smoothedSpeed <= 0.0) {
                                instantSpeed
                            } else {
                                smoothedSpeed * 0.65 + instantSpeed * 0.35
                            }

                            val progress = if (totalBytes > 0) {
                                (currentBytes.toDouble() / totalBytes.toDouble()).coerceIn(0.0, 1.0)
                            } else {
                                -1.0
                            }
                            val remainingMs = if (totalBytes > currentBytes && smoothedSpeed > 1.0) {
                                (((totalBytes - currentBytes) / smoothedSpeed) * 1000.0).toLong()
                            } else {
                                -1L
                            }

                            synchronized(record) {
                                record.downloadedBytes = currentBytes
                                record.progress = progress
                                record.bytesPerSecond = smoothedSpeed
                                record.estimatedRemainingMs = remainingMs
                                record.updatedAtMs = now
                            }
                            onTaskUpdate(record)
                            notificationManager.updateTaskNotification(record)
                            lastEmitTime = now
                            lastEmitBytes = currentBytes
                        }
                    }
                }
            }

            if (control.isStopped()) {
                return AttemptOutcome(completed = false, recoverable = true)
            }

            // 修复 AND-3：已知 Content-Length 时校验是否提前 EOF 截断
            if (totalBytes > 0L && currentBytes < totalBytes) {
                return AttemptOutcome(
                    completed = false,
                    recoverable = true,
                    errorCode = "premature_eof",
                    errorMessage = "Unexpected EOF: received $currentBytes of $totalBytes bytes"
                )
            }

            return finalizeCompletedPartFile(record, partFile, totalBytes)
        } catch (e: Exception) {
            if (control.isStopped()) {
                return AttemptOutcome(completed = false, recoverable = true)
            }
            return AttemptOutcome(
                completed = false,
                recoverable = true,
                errorCode = "network_error",
                errorMessage = e.message ?: e.javaClass.simpleName
            )
        } finally {
            if (connection != null) {
                control.unregisterConnection(connection)
                runCatching { connection.disconnect() }
            }
            if (holdsPermit) {
                connectionPool.release()
            }
            if (control.shouldDeletePartialOnExit()) {
                runCatching { partFile.delete() }
                sidecarStore.deleteSidecarFiles(record.savePath)
            }
        }
    }

    private fun finalizeCompletedPartFile(
        record: TaskRecord,
        partFile: File,
        expectedTotal: Long
    ): AttemptOutcome {
        val reqExpectedSize = record.expectedFileSize
        if (reqExpectedSize != null && reqExpectedSize > 0L && partFile.length() != reqExpectedSize) {
            runCatching { partFile.delete() }
            sidecarStore.deleteSidecarFiles(record.savePath)
            return AttemptOutcome(
                completed = false,
                recoverable = false,
                errorCode = "file_size_mismatch",
                errorMessage = "Expected file size $reqExpectedSize bytes, got ${partFile.length()} bytes"
            )
        }

        var computedHash: String? = null
        if (!record.expectedChecksum.isNullOrBlank()) {
            computedHash = fileHelper.computeFileHash(partFile, record.checksumAlgorithm)
            if (!computedHash.equals(record.expectedChecksum, ignoreCase = true)) {
                runCatching { partFile.delete() }
                sidecarStore.deleteSidecarFiles(record.savePath)
                return AttemptOutcome(
                    completed = false,
                    recoverable = false,
                    errorCode = "checksum_mismatch",
                    errorMessage = "Expected ${record.checksumAlgorithm}=${record.expectedChecksum}, got $computedHash"
                )
            }
        }

        val destFile = File(record.savePath)
        try {
            fileHelper.movePartFileToDestination(partFile, destFile)
        } catch (e: Exception) {
            return AttemptOutcome(
                completed = false,
                recoverable = false,
                errorCode = "disk_error",
                errorMessage = e.message ?: "Failed to move completed file"
            )
        }
        sidecarStore.deleteSidecarFiles(record.savePath)

        val finalSize = destFile.length()
        val now = System.currentTimeMillis()
        synchronized(record) {
            record.status = "completed"
            record.downloadedBytes = finalSize
            record.totalBytes = if (expectedTotal > 0L) expectedTotal else finalSize
            record.progress = 1.0
            record.bytesPerSecond = 0.0
            record.estimatedRemainingMs = 0L
            record.activeChunkCount = 0
            record.computedChecksum = computedHash
            record.error = null
            record.completedAtMs = now
            record.updatedAtMs = now
            for (c in record.chunks) {
                c.status = "completed"
                c.downloadedBytes = c.totalBytes
            }
        }
        onPersist()
        onTaskUpdate(record)
        notificationManager.updateTaskNotification(record)
        return AttemptOutcome(completed = true)
    }

    private fun failTask(
        record: TaskRecord,
        code: String,
        message: String,
        httpStatusCode: Int?,
        recoverable: Boolean
    ) {
        val now = System.currentTimeMillis()
        synchronized(record) {
            record.status = "failed"
            record.bytesPerSecond = 0.0
            record.estimatedRemainingMs = -1L
            record.activeChunkCount = 0
            record.error = ErrorRecord(
                code = code,
                message = message,
                httpStatusCode = httpStatusCode,
                isRecoverable = recoverable
            )
            record.updatedAtMs = now
        }
        onPersist()
        onTaskUpdate(record)
        notificationManager.updateTaskNotification(record)
    }

    private fun sleepInterruptibly(
        delayMs: Long,
        control: WorkerControl,
        abortFlag: AtomicBoolean? = null
    ): Boolean {
        var remaining = delayMs
        while (remaining > 0L && !control.isStopped() && abortFlag?.get() != true && !detachedProvider()) {
            val slice = min(50L, remaining)
            try {
                Thread.sleep(slice)
            } catch (_: InterruptedException) {
                return false
            }
            remaining -= slice
        }
        return !control.isStopped() && abortFlag?.get() != true && !detachedProvider()
    }
}
