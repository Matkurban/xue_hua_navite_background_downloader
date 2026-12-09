package com.kurban.xue_hua_navite_background_downloader.notification

import android.Manifest
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import com.kurban.xue_hua_navite_background_downloader.models.TaskRecord
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap

/**
 * Android 任务级系统通知管理器。
 *
 * Manages per-task Android system notifications with per-task synchronization to prevent
 * stale progress updates from resurrecting cancelled notifications.
 */
internal class DownloadNotificationManager(
    private val contextProvider: () -> Context,
    private val sdkIntProvider: () -> Int,
    private val channelIdProvider: () -> String,
    private val channelNameProvider: () -> String,
    private val globalEnabledProvider: () -> Boolean
) {
    private val taskLocks = ConcurrentHashMap<String, Any>()

    private fun lockFor(taskId: String): Any =
        taskLocks.computeIfAbsent(taskId) { Any() }

    fun ensureNotificationChannel() {
        if (sdkIntProvider() < Build.VERSION_CODES.O) return
        try {
            val manager = contextProvider().getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager
                ?: return
            val channelId = channelIdProvider()
            if (manager.getNotificationChannel(channelId) == null) {
                val channel = NotificationChannel(
                    channelId,
                    channelNameProvider(),
                    NotificationManager.IMPORTANCE_LOW
                ).apply {
                    description = "Background file download progress notifications"
                    setShowBadge(false)
                }
                manager.createNotificationChannel(channel)
            }
        } catch (_: Throwable) {
            // Ignore in unit tests or restricted contexts.
        }
    }

    fun updateTaskNotification(record: TaskRecord) {
        if (!globalEnabledProvider() || !record.notificationConfig.enabled) return
        val ctx = contextProvider()
        if (sdkIntProvider() >= Build.VERSION_CODES.TIRAMISU) {
            val granted = ctx.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) ==
                PackageManager.PERMISSION_GRANTED
            if (!granted) return
        }

        val taskId = record.taskId
        synchronized(lockFor(taskId)) {
            val fileName: String
            val status: String
            val progress: Double
            val bytesPerSecond: Double
            val totalBytes: Long
            val errorMessage: String?
            synchronized(record) {
                fileName = record.fileName
                status = record.status
                progress = record.progress
                bytesPerSecond = record.bytesPerSecond
                totalBytes = record.totalBytes
                errorMessage = record.error?.message
            }
            if (status == "canceled") return

            try {
                ensureNotificationChannel()
                val manager = ctx.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager
                    ?: return
                val cfg = record.notificationConfig
                val title = cfg.title ?: fileName
                val progressPct = if (progress >= 0.0) (progress * 100.0).toInt().coerceIn(0, 100) else 0
                val speedText = formatSpeed(bytesPerSecond)

                val builder = if (sdkIntProvider() >= Build.VERSION_CODES.O) {
                    Notification.Builder(ctx, channelIdProvider())
                } else {
                    @Suppress("DEPRECATION")
                    Notification.Builder(ctx)
                }

                builder.setContentTitle(title)
                when (status) {
                    "running" -> {
                        val body = formatTemplate(
                            cfg.runningBody ?: "Downloading {fileName} ({progress}%)",
                            fileName,
                            progressPct,
                            speedText
                        )
                        builder.setContentText(body)
                        builder.setSmallIcon(android.R.drawable.stat_sys_download)
                        builder.setOngoing(true)
                        if (cfg.showProgress) {
                            if (totalBytes > 0L) {
                                builder.setProgress(100, progressPct, false)
                            } else {
                                builder.setProgress(0, 0, true)
                            }
                        }
                    }
                    "paused" -> {
                        builder.setContentText("Paused ($progressPct%)")
                        builder.setSmallIcon(android.R.drawable.stat_sys_download_done)
                        builder.setOngoing(false)
                        if (cfg.showProgress && totalBytes > 0L) {
                            builder.setProgress(100, progressPct, false)
                        }
                    }
                    "completed" -> {
                        val body = formatTemplate(
                            cfg.completedBody ?: "Download completed: {fileName}",
                            fileName,
                            100,
                            speedText
                        )
                        builder.setContentText(body)
                        builder.setSmallIcon(android.R.drawable.stat_sys_download_done)
                        builder.setOngoing(false)
                        builder.setAutoCancel(true)
                        builder.setProgress(0, 0, false)
                    }
                    "failed" -> {
                        val body = formatTemplate(
                            cfg.failedBody ?: "Download failed: ${errorMessage ?: fileName}",
                            fileName,
                            progressPct,
                            speedText
                        )
                        builder.setContentText(body)
                        builder.setSmallIcon(android.R.drawable.stat_notify_error)
                        builder.setOngoing(false)
                        builder.setAutoCancel(true)
                        builder.setProgress(0, 0, false)
                    }
                    else -> return
                }
                val latestStatus = synchronized(record) { record.status }
                if (latestStatus == "canceled" || latestStatus != status) return
                manager.notify(notificationIdForTask(taskId), builder.build())
            } catch (_: Throwable) {
                // Ignore notification errors in headless/test environments.
            }
        }
    }

    fun cancelTaskNotification(taskId: String) {
        synchronized(lockFor(taskId)) {
            try {
                val manager = contextProvider().getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager
                manager?.cancel(notificationIdForTask(taskId))
            } catch (_: Throwable) {
                // Ignore in tests.
            }
        }
    }

    private fun notificationIdForTask(taskId: String): Int =
        100000 + (taskId.hashCode() and 0x0FFFFFFF)

    internal fun formatTemplate(
        template: String,
        fileName: String,
        progressPct: Int,
        speed: String
    ): String {
        return template
            .replace("{fileName}", fileName)
            .replace("{filename}", fileName)
            .replace("{progress}", progressPct.toString())
            .replace("{speed}", speed)
    }

    private fun formatSpeed(bytesPerSecond: Double): String {
        return when {
            bytesPerSecond >= 1024 * 1024 ->
                String.format(Locale.US, "%.1f MB/s", bytesPerSecond / (1024.0 * 1024.0))
            bytesPerSecond >= 1024 ->
                String.format(Locale.US, "%.1f KB/s", bytesPerSecond / 1024.0)
            else ->
                String.format(Locale.US, "%.0f B/s", bytesPerSecond)
        }
    }
}
