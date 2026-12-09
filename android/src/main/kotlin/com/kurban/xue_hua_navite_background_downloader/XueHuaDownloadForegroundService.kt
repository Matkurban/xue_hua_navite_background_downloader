package com.kurban.xue_hua_navite_background_downloader

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import com.kurban.xue_hua_navite_background_downloader.service.DefaultServiceDispatcher
import com.kurban.xue_hua_navite_background_downloader.service.ServiceDispatcher

/**
 * 在活跃后台下载任务执行期间保持 Android 宿主进程存活的前台服务。
 *
 * Foreground service that keeps the host Android process alive while active background
 * download tasks are executing.
 */
open class XueHuaDownloadForegroundService : Service() {

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent == null) {
            stopSelfWithStartId(startId)
            return START_NOT_STICKY
        }

        val action = intent.action
        if (action == ACTION_STOP) {
            val shouldStop = synchronized(stateLock) {
                if (activeService === this) {
                    activeService = null
                    isForegroundRunning = false
                }
                val stop = !isRequested || stopPending
                if (stop) {
                    isRequested = false
                    stopPending = false
                }
                stop
            }
            if (shouldStop) {
                stopForegroundCompat()
                stopSelfWithStartId(startId)
            }
            return START_NOT_STICKY
        }

        val (channelId, channelName, activeCount) = synchronized(stateLock) {
            val chId = pendingChannelId ?: intent.getStringExtra(EXTRA_CHANNEL_ID) ?: DEFAULT_CHANNEL_ID
            val chName = pendingChannelName ?: intent.getStringExtra(EXTRA_CHANNEL_NAME) ?: DEFAULT_CHANNEL_NAME
            val count = if (pendingActiveCount > 0) pendingActiveCount else intent.getIntExtra(EXTRA_ACTIVE_COUNT, 1)
            Triple(chId, chName, count)
        }

        ensureChannel(channelId, channelName)
        val notification = buildSummaryNotification(channelId, activeCount)

        try {
            startForegroundCompat(notification)
        } catch (_: Throwable) {
            synchronized(stateLock) {
                if (activeService === this) {
                    activeService = null
                }
                isRequested = false
                isForegroundRunning = false
                stopPending = false
            }
            stopSelfWithStartId(startId)
            return START_NOT_STICKY
        }

        val shouldStopImmediately = synchronized(stateLock) {
            lastStartId = startId
            if (stopPending || !isRequested) {
                if (activeService === this) {
                    activeService = null
                }
                isRequested = false
                isForegroundRunning = false
                stopPending = false
                true
            } else {
                activeService = this
                isForegroundRunning = true
                stopPending = false
                false
            }
        }

        if (shouldStopImmediately) {
            stopForegroundCompat()
            stopSelfWithStartId(startId)
        }

        return START_NOT_STICKY
    }

    override fun onTimeout(startId: Int, fgsType: Int) {
        synchronized(stateLock) {
            if (activeService === this) {
                activeService = null
            }
            isRequested = false
            isForegroundRunning = false
            stopPending = false
        }
        stopForegroundCompat()
        stopSelfWithStartId(startId)
    }

    override fun onDestroy() {
        synchronized(stateLock) {
            if (activeService === this) {
                activeService = null
                isForegroundRunning = false
                isRequested = false
                stopPending = false
            }
        }
        super.onDestroy()
    }

    internal open fun startForegroundCompat(notification: Notification) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            startForeground(
                SUMMARY_NOTIFICATION_ID,
                notification,
                ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC
            )
        } else {
            startForeground(SUMMARY_NOTIFICATION_ID, notification)
        }
    }

    internal open fun ensureChannel(channelId: String, channelName: String) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val manager = getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager
                ?: return
            val existing = manager.getNotificationChannel(channelId)
            if (existing == null) {
                val channel = NotificationChannel(
                    channelId,
                    channelName,
                    NotificationManager.IMPORTANCE_LOW
                ).apply {
                    description = "Background file download progress notifications"
                    setShowBadge(false)
                }
                manager.createNotificationChannel(channel)
            }
        }
    }

    internal open fun buildSummaryNotification(channelId: String, activeCount: Int): Notification {
        val builder = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            Notification.Builder(this, channelId)
        } else {
            @Suppress("DEPRECATION")
            Notification.Builder(this)
        }
        return builder
            .setContentTitle("Background Downloader")
            .setContentText("$activeCount download task(s) in progress")
            .setSmallIcon(android.R.drawable.stat_sys_download)
            .setOngoing(true)
            .build()
    }

    internal open fun updateSummaryNotification(
        channelId: String,
        channelName: String,
        activeCount: Int
    ) {
        try {
            ensureChannel(channelId, channelName)
            val notification = buildSummaryNotification(channelId, activeCount)
            val manager = getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager
            manager?.notify(SUMMARY_NOTIFICATION_ID, notification)
        } catch (_: Throwable) {
            // Ignore notification update errors on restricted contexts.
        }
    }

    internal open fun stopForegroundCompat() {
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                stopForeground(STOP_FOREGROUND_REMOVE)
            } else {
                @Suppress("DEPRECATION")
                stopForeground(true)
            }
        } catch (_: Throwable) {
        }
    }

    internal open fun stopSelfWithStartId(startId: Int) {
        stopSelf(startId)
    }

    internal fun stopFromPlugin(startId: Int) {
        stopForegroundCompat()
        stopSelfWithStartId(startId)
    }

    companion object {
        const val ACTION_START = "com.kurban.xue_hua_navite_background_downloader.START_FG"
        const val ACTION_STOP = "com.kurban.xue_hua_navite_background_downloader.STOP_FG"
        const val EXTRA_CHANNEL_ID = "channel_id"
        const val EXTRA_CHANNEL_NAME = "channel_name"
        const val EXTRA_ACTIVE_COUNT = "active_count"
        const val DEFAULT_CHANNEL_ID = "xue_hua_background_downloader"
        const val DEFAULT_CHANNEL_NAME = "Background Downloads"
        const val SUMMARY_NOTIFICATION_ID = 98400

        private val mainHandler: Handler by lazy { Handler(Looper.getMainLooper()) }
        internal var mainThreadPoster: (Runnable) -> Unit = { mainHandler.post(it) }

        private val stateLock = Any()
        private var isRequested: Boolean = false
        private var isForegroundRunning: Boolean = false
        private var stopPending: Boolean = false
        private var lastStartId: Int = -1
        private var activeService: XueHuaDownloadForegroundService? = null
        private var pendingChannelId: String? = null
        private var pendingChannelName: String? = null
        private var pendingActiveCount: Int = 0

        internal fun defaultDispatcher(context: Context): ServiceDispatcher =
            DefaultServiceDispatcher(context.applicationContext)

        internal fun syncServiceState(
            shouldRun: Boolean,
            channelId: String,
            channelName: String,
            activeCount: Int,
            dispatcher: ServiceDispatcher
        ) {
            if (shouldRun && activeCount > 0) {
                var runningService: XueHuaDownloadForegroundService? = null
                var shouldStartService = false
                synchronized(stateLock) {
                    pendingChannelId = channelId
                    pendingChannelName = channelName
                    pendingActiveCount = activeCount
                    stopPending = false
                    if (isForegroundRunning && activeService != null) {
                        isRequested = true
                        runningService = activeService
                    } else if (!isRequested) {
                        isRequested = true
                        shouldStartService = true
                    }
                    // When isRequested == true && !isForegroundRunning, startService was already
                    // dispatched; only update pending counts for onStartCommand to pick up.
                }
                val svc = runningService
                if (svc != null) {
                    mainThreadPoster(Runnable {
                        val canUpdate = synchronized(stateLock) {
                            isRequested && isForegroundRunning && activeService === svc
                        }
                        if (canUpdate) {
                            svc.updateSummaryNotification(channelId, channelName, activeCount)
                        }
                    })
                    return
                }
                if (shouldStartService) {
                    try {
                        dispatcher.startService(channelId, channelName, activeCount)
                    } catch (_: Throwable) {
                        synchronized(stateLock) {
                            if (!isForegroundRunning) {
                                isRequested = false
                                stopPending = false
                            }
                        }
                    }
                }
                return
            }

            var runningService: XueHuaDownloadForegroundService? = null
            var targetStartId = -1
            var fallbackStopService = false

            synchronized(stateLock) {
                pendingActiveCount = 0
                if (!isRequested && !isForegroundRunning) {
                    return
                }
                if (isRequested && !isForegroundRunning) {
                    isRequested = false
                    stopPending = true
                    return
                }
                isRequested = false
                stopPending = true
                runningService = activeService
                targetStartId = lastStartId
                if (runningService == null || targetStartId < 0) {
                    activeService = null
                    isForegroundRunning = false
                    stopPending = false
                    fallbackStopService = true
                }
            }

            val svc = runningService
            if (svc != null && targetStartId >= 0) {
                mainThreadPoster(Runnable {
                    val shouldExecuteStop = synchronized(stateLock) {
                        if (!isRequested && activeService === svc && lastStartId == targetStartId) {
                            activeService = null
                            isForegroundRunning = false
                            stopPending = false
                            true
                        } else {
                            false
                        }
                    }
                    if (shouldExecuteStop) {
                        try {
                            svc.stopFromPlugin(targetStartId)
                        } catch (_: Throwable) {
                            try {
                                dispatcher.stopService()
                            } catch (_: Throwable) {
                            }
                        }
                    }
                })
            } else if (fallbackStopService) {
                try {
                    dispatcher.stopService()
                } catch (_: Throwable) {
                }
            }
        }

        internal fun resetStateForTesting() {
            synchronized(stateLock) {
                isRequested = false
                isForegroundRunning = false
                stopPending = false
                lastStartId = -1
                activeService = null
                pendingChannelId = null
                pendingChannelName = null
                pendingActiveCount = 0
            }
            mainThreadPoster = { mainHandler.post(it) }
        }

        internal fun isStopPendingForTesting(): Boolean = synchronized(stateLock) { stopPending }

        internal fun isRequestedForTesting(): Boolean = synchronized(stateLock) { isRequested }

        internal fun isForegroundRunningForTesting(): Boolean =
            synchronized(stateLock) { isForegroundRunning }
    }
}
