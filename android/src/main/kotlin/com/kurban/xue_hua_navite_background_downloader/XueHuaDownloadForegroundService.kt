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

/**
 * 在活跃后台下载任务执行期间保持 Android 宿主进程存活的前台服务。
 *
 * Foreground service that keeps the host Android process alive while active background
 * download tasks are executing.
 *
 * 生命周期协调规则 / Lifecycle coordination rules:
 * - 未请求启动服务时绝不发送 `startService(ACTION_STOP)`。
 * - 已在前台运行时，仅原地刷新汇总通知而不重复调用 `startForegroundService(ACTION_START)`。
 * - 若在 `onStartCommand` 调用 `startForeground()` 前活跃任务降为 0，则标记 `stopPending` 并在完成 `startForeground()` 后通过 `stopSelf(startId)` 安全停止。
 * - 所有停止操作均在主线程串行执行且使用 `stopSelf(startId)`，返回值始终为 `START_NOT_STICKY`。
 */
open class XueHuaDownloadForegroundService : Service() {

    /**
     * 该服务不支持绑定，始终返回 `null`。
     *
     * Binding is not supported by this service; always returns `null`.
     *
     * @param intent 绑定意图 / The binding intent.
     * @return 始终返回 `null` / Always returns `null`.
     */
    override fun onBind(intent: Intent?): IBinder? = null

    /**
     * 处理前台服务启动或停止命令，严格满足 Android 前台服务契约。
     *
     * Handles foreground service start and stop commands while satisfying the Android foreground service contract.
     *
     * @param intent 触发服务的意图 / Intent supplied to `startService` or `startForegroundService`.
     * @param flags 启动标志位 / Additional flags about this start request.
     * @param startId 本次启动请求的唯一整型 ID / Unique integer representing this specific request to start.
     * @return 始终返回 [START_NOT_STICKY] / Always returns [START_NOT_STICKY].
     */
    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent == null) {
            stopSelfWithStartId(startId)
            return START_NOT_STICKY
        }

        val action = intent.action
        if (action == ACTION_STOP) {
            val shouldStop = synchronized(stateLock) {
                if (activeService === this) {
                    isForegroundRunning = false
                }
                !isRequested || stopPending
            }
            if (shouldStop) {
                stopForegroundCompat()
                stopSelfWithStartId(startId)
            }
            return START_NOT_STICKY
        }

        val channelId = intent.getStringExtra(EXTRA_CHANNEL_ID) ?: DEFAULT_CHANNEL_ID
        val channelName = intent.getStringExtra(EXTRA_CHANNEL_NAME) ?: DEFAULT_CHANNEL_NAME
        val activeCount = intent.getIntExtra(EXTRA_ACTIVE_COUNT, 1)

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

    /**
     * 响应 Android 15+ 前台服务超时回调，优雅释放前台状态并停止服务。
     *
     * Handles Android 15+ foreground service timeout callbacks by cleanly stopping foreground state and self-stopping.
     *
     * @param startId 触发超时的启动 ID / The startId associated with the timed-out foreground service.
     * @param fgsType 超时的前台服务类型 / Foreground service type that timed out.
     */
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

    /**
     * 服务销毁时清理静态活跃引用与前台运行标记。
     *
     * Cleans up static active service references and foreground state flags on service destruction.
     */
    override fun onDestroy() {
        synchronized(stateLock) {
            if (activeService === this) {
                activeService = null
                isForegroundRunning = false
                if (!stopPending) {
                    isRequested = false
                }
            }
        }
        super.onDestroy()
    }

    /**
     * 兼容不同 Android API 级别调用 `startForeground`。
     *
     * Invokes `startForeground` in an API-level-compatible manner.
     *
     * @param notification 前台服务汇总通知对象 / Summary notification to display for the foreground service.
     */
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

    /**
     * 确保 Android 8.0+ 通知渠道已创建。
     *
     * Ensures the notification channel exists on Android 8.0+ (API 26+).
     *
     * @param channelId 通知渠道 ID / Notification channel identifier.
     * @param channelName 通知渠道显示名称 / Human-readable notification channel name.
     */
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

    /**
     * 构建前台服务汇总通知。
     *
     * Builds the ongoing summary notification for the foreground service.
     *
     * @param channelId 通知渠道 ID / Notification channel identifier.
     * @param activeCount 当前活跃下载任务数量（按任务数统计） / Number of currently active download tasks.
     * @return 构建完成的 [Notification] 实例 / The constructed [Notification].
     */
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

    /**
     * 原地刷新前台服务汇总通知而不重新启动服务。
     *
     * Updates the foreground summary notification in place without restarting the service.
     *
     * @param channelId 通知渠道 ID / Notification channel identifier.
     * @param channelName 通知渠道名称 / Notification channel name.
     * @param activeCount 当前活跃下载任务数 / Number of currently active download tasks.
     */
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

    /**
     * 兼容各 Android 版本退出前台状态并移除汇总通知。
     *
     * Stops foreground state and removes the summary notification across Android API levels.
     */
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

    /**
     * 使用指定 [startId] 调用 `stopSelf(startId)` 停止服务。
     *
     * Stops this service using the specified [startId] via `stopSelf(startId)`.
     *
     * @param startId 最近一次处理的启动 ID / Most recent startId to stop safely.
     */
    internal open fun stopSelfWithStartId(startId: Int) {
        stopSelf(startId)
    }

    /**
     * 供插件在主线程安全触发进程内前台服务停止。
     *
     * Invoked by the plugin on the main thread to stop the active foreground service in-process.
     *
     * @param startId 目标停止的启动 ID / Target startId to stop.
     */
    internal fun stopFromPlugin(startId: Int) {
        stopForegroundCompat()
        stopSelfWithStartId(startId)
    }

    /**
     * 前台服务启停派发器接口（便于单元测试替换系统调用）。
     *
     * Dispatcher interface for starting and stopping the foreground service (testable seam).
     */
    internal interface ServiceDispatcher {
        /**
         * 请求启动前台服务。
         *
         * Requests starting the foreground service.
         *
         * @param channelId 通知渠道 ID / Notification channel identifier.
         * @param channelName 通知渠道名称 / Notification channel name.
         * @param activeCount 活跃下载任务数 / Active download task count.
         */
        fun startService(channelId: String, channelName: String, activeCount: Int)

        /**
         * 请求停止前台服务。
         *
         * Requests stopping the foreground service.
         */
        fun stopService()
    }

    /**
     * 前台服务伴生对象，持有常量与进程内生命周期状态机。
     *
     * Companion object holding constants and the in-process foreground service state machine.
     */
    companion object {
        /** 启动前台服务意图动作 / Intent action to start the foreground service. */
        const val ACTION_START = "com.kurban.xue_hua_navite_background_downloader.START_FG"

        /** 停止前台服务意图动作 / Intent action to stop the foreground service. */
        const val ACTION_STOP = "com.kurban.xue_hua_navite_background_downloader.STOP_FG"

        /** 通知渠道 ID 附加参数键 / Intent extra key for notification channel ID. */
        const val EXTRA_CHANNEL_ID = "channel_id"

        /** 通知渠道名称附加参数键 / Intent extra key for notification channel name. */
        const val EXTRA_CHANNEL_NAME = "channel_name"

        /** 活跃任务数附加参数键 / Intent extra key for active download task count. */
        const val EXTRA_ACTIVE_COUNT = "active_count"

        /** 默认通知渠道 ID / Default notification channel identifier. */
        const val DEFAULT_CHANNEL_ID = "xue_hua_background_downloader"

        /** 默认通知渠道名称 / Default notification channel name. */
        const val DEFAULT_CHANNEL_NAME = "Background Downloads"

        /** 汇总前台通知固定 ID / Fixed notification ID for the foreground summary notification. */
        const val SUMMARY_NOTIFICATION_ID = 98400

        private val mainHandler: Handler by lazy { Handler(Looper.getMainLooper()) }
        internal var mainThreadPoster: (Runnable) -> Unit = { mainHandler.post(it) }

        private val stateLock = Any()
        private var isRequested: Boolean = false
        private var isForegroundRunning: Boolean = false
        private var stopPending: Boolean = false
        private var lastStartId: Int = -1
        private var activeService: XueHuaDownloadForegroundService? = null

        /**
         * 创建基于系统 [Context] 的默认前台服务派发器。
         *
         * Creates the default [ServiceDispatcher] backed by the application [Context].
         *
         * @param context Android 上下文 / Android context.
         * @return 默认服务派发器实现 / Default [ServiceDispatcher] implementation.
         */
        internal fun defaultDispatcher(context: Context): ServiceDispatcher {
            val appContext = context.applicationContext
            return object : ServiceDispatcher {
                override fun startService(channelId: String, channelName: String, activeCount: Int) {
                    val intent = Intent(appContext, XueHuaDownloadForegroundService::class.java).apply {
                        action = ACTION_START
                        putExtra(EXTRA_CHANNEL_ID, channelId)
                        putExtra(EXTRA_CHANNEL_NAME, channelName)
                        putExtra(EXTRA_ACTIVE_COUNT, activeCount)
                    }
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                        appContext.startForegroundService(intent)
                    } else {
                        appContext.startService(intent)
                    }
                }

                override fun stopService() {
                    val intent = Intent(appContext, XueHuaDownloadForegroundService::class.java)
                    appContext.stopService(intent)
                }
            }
        }

        /**
         * 根据当前活跃任务数同步前台服务状态机（启动、刷新通知或安全停止）。
         *
         * Synchronizes the foreground service state machine according to active task count.
         *
         * @param shouldRun 是否应当保持前台服务运行 / Whether the foreground service should be active.
         * @param channelId 通知渠道 ID / Notification channel identifier.
         * @param channelName 通知渠道名称 / Notification channel name.
         * @param activeCount 当前活跃任务数量 / Current active task count.
         * @param dispatcher 服务启停派发器 / Service dispatcher to execute OS calls.
         */
        internal fun syncServiceState(
            shouldRun: Boolean,
            channelId: String,
            channelName: String,
            activeCount: Int,
            dispatcher: ServiceDispatcher
        ) {
            if (shouldRun && activeCount > 0) {
                val runningService = synchronized(stateLock) {
                    stopPending = false
                    isRequested = true
                    if (isForegroundRunning && activeService != null) {
                        activeService
                    } else {
                        null
                    }
                }
                if (runningService != null) {
                    runningService.updateSummaryNotification(channelId, channelName, activeCount)
                    return
                }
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
                return
            }

            var runningService: XueHuaDownloadForegroundService? = null
            var targetStartId = -1
            var fallbackStopService = false

            synchronized(stateLock) {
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

        /**
         * 重置静态状态机状态（仅供单元测试使用）。
         *
         * Resets static state machine fields (for unit testing only).
         */
        internal fun resetStateForTesting() {
            synchronized(stateLock) {
                isRequested = false
                isForegroundRunning = false
                stopPending = false
                lastStartId = -1
                activeService = null
            }
            mainThreadPoster = { mainHandler.post(it) }
        }

        /**
         * 返回当前是否处于待停止状态（仅供单元测试使用）。
         *
         * Returns whether a deferred stop is pending (for unit testing only).
         *
         * @return 待停止标志 / Pending stop flag.
         */
        internal fun isStopPendingForTesting(): Boolean = synchronized(stateLock) { stopPending }

        /**
         * 返回当前是否已请求启动前台服务（仅供单元测试使用）。
         *
         * Returns whether foreground service start is currently requested (for unit testing only).
         *
         * @return 已请求标志 / Requested flag.
         */
        internal fun isRequestedForTesting(): Boolean = synchronized(stateLock) { isRequested }

        /**
         * 返回当前是否正在前台运行（仅供单元测试使用）。
         *
         * Returns whether the service is currently running in foreground (for unit testing only).
         *
         * @return 前台运行标志 / Foreground running flag.
         */
        internal fun isForegroundRunningForTesting(): Boolean =
            synchronized(stateLock) { isForegroundRunning }
    }
}
