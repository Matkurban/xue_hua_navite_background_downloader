package com.kurban.xue_hua_navite_background_downloader

import android.Manifest
import android.app.Activity
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.content.Context
import android.content.pm.PackageManager
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import android.os.Build
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.os.StatFs
import io.flutter.embedding.engine.plugins.FlutterPlugin
import io.flutter.embedding.engine.plugins.activity.ActivityAware
import io.flutter.embedding.engine.plugins.activity.ActivityPluginBinding
import io.flutter.plugin.common.EventChannel
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import io.flutter.plugin.common.MethodChannel.MethodCallHandler
import io.flutter.plugin.common.MethodChannel.Result
import io.flutter.plugin.common.PluginRegistry
import org.json.JSONArray
import org.json.JSONObject
import java.io.BufferedInputStream
import java.io.File
import java.io.FileInputStream
import java.io.RandomAccessFile
import java.net.HttpURLConnection
import java.net.URI
import java.net.URL
import java.net.URLDecoder
import java.nio.ByteBuffer
import java.nio.channels.FileChannel
import java.security.MessageDigest
import java.util.Locale
import java.util.UUID
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.CountDownLatch
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.Future
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/**
 * Android 平台原生多任务分片后台下载插件实现。
 *
 * Native multi-task parallel multipart background downloader implementation for Android.
 *
 * 核心特性 / Core features:
 * - 按优先级调度的多任务并发队列（支持可配置 `maxConcurrentTasks` 与全局连接池 `maxTotalConnections`）
 * - 默认开启的 3 线程原生分片下载引擎（支持 `rangeGet` / `headFirst` / `headOnly` 探测、`FileChannel` 绝对偏移并发写入、`.part.meta` 原子持久化）
 * - 全局与单任务令牌桶带宽限速、磁盘空间预检、文件预分配、`If-Range`/`ETag` 一致性校验与自动重置
 * - 本地 JSON 任务队列持久化（`xue_hua_downloader_tasks.json`）与 MD5/SHA-256 完整性校验
 * - 内置系统进度通知、Android 前台服务保活与非计费网络约束检测
 */
class XueHuaNaviteBackgroundDownloaderPlugin :
    FlutterPlugin,
    MethodCallHandler,
    EventChannel.StreamHandler,
    ActivityAware,
    PluginRegistry.RequestPermissionsResultListener {

    private lateinit var methodChannel: MethodChannel
    private lateinit var eventChannel: EventChannel

    /** Android 应用上下文 / Android application context. */
    internal lateinit var applicationContext: Context

    private val mainHandler: Handler by lazy { Handler(Looper.getMainLooper()) }

    /** 主线程回调派发函数（测试可覆写） / Main-thread poster seam for unit testing. */
    internal var mainThreadPoster: (Runnable) -> Unit = { mainHandler.post(it) }

    /** Android SDK 版本提供器（测试可覆写） / Android SDK version provider seam for unit testing. */
    internal var sdkIntProvider: () -> Int = { Build.VERSION.SDK_INT }

    /** 前台服务派发器（测试可覆写） / Foreground service dispatcher seam for unit testing. */
    internal var foregroundServiceDispatcher: XueHuaDownloadForegroundService.ServiceDispatcher? = null

    @Volatile
    private var eventSink: EventChannel.EventSink? = null

    @Volatile
    private var activity: Activity? = null
    private var activityBinding: ActivityPluginBinding? = null
    private val permissionLock = Any()
    private val pendingPermissionResults = mutableListOf<Result>()
    private var isRequestingNotificationPermission = false

    // 全局配置 / Global downloader configuration
    @Volatile
    private var maxConcurrentTasks: Int = 3
    @Volatile
    private var connectTimeoutMs: Int = 15000
    @Volatile
    private var readTimeoutMs: Int = 30000
    @Volatile
    private var progressUpdateIntervalMs: Long = 250L
    @Volatile
    private var enableNotifications: Boolean = true
    @Volatile
    private var notificationChannelId: String = "xue_hua_background_downloader"
    @Volatile
    private var notificationChannelName: String = "Background Downloads"
    @Volatile
    private var userAgent: String = DEFAULT_USER_AGENT
    @Volatile
    private var defaultHeaders: Map<String, String> = emptyMap()
    @Volatile
    private var autoResumeOnStartup: Boolean = false
    @Volatile
    private var multipartConfig: MultipartConfigRecord = MultipartConfigRecord()
    @Volatile
    private var maxTotalConnections: Int = 12
    @Volatile
    private var maxBytesPerSecond: Long = 0L
    @Volatile
    private var bufferSizeBytes: Int = 64 * 1024
    @Volatile
    private var checkDiskSpace: Boolean = true
    @Volatile
    private var maxRedirects: Int = 10

    @Volatile
    private var isDetached: Boolean = false

    private val tasks = ConcurrentHashMap<String, TaskRecord>()
    private val activeWorkers = ConcurrentHashMap<String, WorkerControl>()
    private val exitingWorkers = mutableMapOf<String, MutableSet<WorkerControl>>()
    private val executorLock = Any()
    private var workerPool: ExecutorService = Executors.newCachedThreadPool()
    private var controlExecutor: ExecutorService = Executors.newSingleThreadExecutor()
    private val queueLock = Any()
    private val persistenceLock = Any()
    private val connectionPool = ConnectionPermitPool(12)
    private val globalBandwidthLimiter = BandwidthLimiter(0L)

    /**
     * 获取或重建下载工作线程池。
     *
     * Returns the active worker thread pool, recreating it if previously shut down.
     *
     * @return 可用的工作线程池 / An active [ExecutorService] for download workers.
     */
    private fun getWorkerPool(): ExecutorService = synchronized(executorLock) {
        if (workerPool.isShutdown) {
            workerPool = Executors.newCachedThreadPool()
        }
        workerPool
    }

    /**
     * 获取或重建串行控制执行器（用于暂停/恢复等阻塞等待操作）。
     *
     * Returns the single-threaded control executor used for pause/resume coordination.
     *
     * @return 可用的串行控制执行器 / An active single-thread [ExecutorService].
     */
    private fun getControlExecutor(): ExecutorService = synchronized(executorLock) {
        if (controlExecutor.isShutdown) {
            controlExecutor = Executors.newSingleThreadExecutor()
        }
        controlExecutor
    }

    /**
     * 在后台控制执行器上异步执行控制操作，并将结果安全回传至主线程 [Result]。
     *
     * Executes a control operation asynchronously on the control executor and delivers
     * the result or error back to Flutter on the main thread.
     *
     * @param result Flutter 方法通道回调 / Flutter [MethodChannel.Result] callback.
     * @param block 待执行的控制逻辑代码块 / Control operation block returning a serializable payload.
     */
    internal fun executeControlAsync(result: Result, block: () -> Any?) {
        try {
            getControlExecutor().execute {
                try {
                    val payload = block()
                    mainThreadPoster(Runnable { result.success(payload) })
                } catch (t: Throwable) {
                    mainThreadPoster(Runnable {
                        result.error("control_error", t.message ?: t.javaClass.simpleName, null)
                    })
                }
            }
        } catch (t: Throwable) {
            mainThreadPoster(Runnable {
                result.error("control_error", t.message ?: t.javaClass.simpleName, null)
            })
        }
    }

    /**
     * 注册一个模拟运行中的任务（仅供单元测试验证暂停与取消竞态）。
     *
     * Registers a synthetic running task for unit testing pause/cancel race conditions.
     *
     * @param taskId 任务唯一 ID / Task identifier.
     * @param savePath 目标文件保存路径 / Destination file path.
     * @param onPausedHook 暂停触发时调用的钩子函数 / Hook invoked when `pause()` is triggered.
     * @return 释放工作线程退出的回调函数 / Callback to signal worker exit.
     */
    internal fun registerRunningTaskForTesting(
        taskId: String,
        savePath: String,
        onPausedHook: () -> Unit
    ): () -> Unit {
        val now = System.currentTimeMillis()
        val record = TaskRecord(
            taskId = taskId,
            url = "https://example.invalid/test.bin",
            saveDirectory = File(savePath).parent ?: "",
            fileName = File(savePath).name,
            savePath = savePath,
            status = "running",
            group = "default",
            priority = "normal",
            conflictResolution = "overwrite",
            method = "GET",
            postBody = null,
            downloadedBytes = 0L,
            totalBytes = 1000L,
            progress = 0.0,
            bytesPerSecond = 0.0,
            estimatedRemainingMs = -1L,
            retryCount = 0,
            maxRetries = 0,
            supportsResume = true,
            allowPause = true,
            requiresUnmeteredNetwork = false,
            expectedChecksum = null,
            checksumAlgorithm = "sha256",
            computedChecksum = null,
            mimeType = null,
            eTag = null,
            lastModified = null,
            error = null,
            createdAtMs = now,
            updatedAtMs = now,
            completedAtMs = null,
            headers = emptyMap(),
            metadata = emptyMap(),
            notificationConfig = NotificationConfigRecord(false, null, null, null, null, false)
        )
        tasks[taskId] = record
        val control = WorkerControl(onPause = onPausedHook)
        activeWorkers[taskId] = control
        return { control.markExited() }
    }

    /**
     * 插件挂载到 Flutter 引擎时初始化通道、通知渠道并恢复持久化任务。
     *
     * Initializes channels, notification channel, and persisted tasks when attached to a Flutter engine.
     *
     * @param flutterPluginBinding Flutter 插件绑定上下文 / Flutter plugin binding context.
     */
    override fun onAttachedToEngine(flutterPluginBinding: FlutterPlugin.FlutterPluginBinding) {
        isDetached = false
        applicationContext = flutterPluginBinding.applicationContext
        methodChannel = MethodChannel(
            flutterPluginBinding.binaryMessenger,
            "com.kurban.xue_hua_navite_background_downloader/methods"
        )
        eventChannel = EventChannel(
            flutterPluginBinding.binaryMessenger,
            "com.kurban.xue_hua_navite_background_downloader/events"
        )
        methodChannel.setMethodCallHandler(this)
        eventChannel.setStreamHandler(this)

        getWorkerPool()
        getControlExecutor()
        ensureNotificationChannel()
        loadPersistedTasks()
    }

    /**
     * 插件从 Flutter 引擎卸载时取消全部在途任务、停止前台服务并关闭线程池。
     *
     * Cancels active workers, stops the foreground service, and shuts down executors on engine detach.
     *
     * @param binding Flutter 插件绑定上下文 / Flutter plugin binding context.
     */
    override fun onDetachedFromEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        isDetached = true
        if (::methodChannel.isInitialized) {
            methodChannel.setMethodCallHandler(null)
        }
        if (::eventChannel.isInitialized) {
            eventChannel.setStreamHandler(null)
        }
        eventSink = null
        completePendingPermissionResults(false)
        val controls = synchronized(queueLock) {
            val list = activeWorkers.values.toList() + exitingWorkers.values.flatten()
            activeWorkers.clear()
            exitingWorkers.clear()
            if (::applicationContext.isInitialized) {
                updateForegroundServiceState()
            }
            list
        }
        for (control in controls) {
            control.cancel()
        }
        synchronized(executorLock) {
            controlExecutor.shutdownNow()
            workerPool.shutdownNow()
        }
    }

    /**
     * 当 Dart 侧开始监听事件通道时绑定 [EventChannel.EventSink]。
     *
     * Binds the [EventChannel.EventSink] when Dart begins listening to task updates.
     *
     * @param arguments 监听参数 / Optional stream arguments.
     * @param events 事件发射器 / Event sink to push task snapshots.
     */
    override fun onListen(arguments: Any?, events: EventChannel.EventSink?) {
        eventSink = events
    }

    /**
     * 当 Dart 侧取消监听事件通道时解绑事件发射器。
     *
     * Clears the event sink when Dart cancels the stream subscription.
     *
     * @param arguments 取消参数 / Optional cancellation arguments.
     */
    override fun onCancel(arguments: Any?) {
        eventSink = null
    }

    /**
     * 绑定 Activity 并注册权限回调监听器。
     *
     * Attaches to the host Activity and registers the permission result listener.
     *
     * @param binding Activity 插件绑定 / Activity plugin binding.
     */
    override fun onAttachedToActivity(binding: ActivityPluginBinding) {
        activity = binding.activity
        activityBinding = binding
        binding.addRequestPermissionsResultListener(this)
    }

    /**
     * 配置变更导致 Activity 临时分离时解除绑定。
     *
     * Unregisters the Activity reference during configuration changes.
     */
    override fun onDetachedFromActivityForConfigChanges() {
        activityBinding?.removeRequestPermissionsResultListener(this)
        activityBinding = null
        activity = null
    }

    /**
     * 配置变更完成后重新绑定 Activity。
     *
     * Reattaches to the host Activity after configuration changes.
     *
     * @param binding 新的 Activity 插件绑定 / New Activity plugin binding.
     */
    override fun onReattachedToActivityForConfigChanges(binding: ActivityPluginBinding) {
        activity = binding.activity
        activityBinding = binding
        binding.addRequestPermissionsResultListener(this)
    }

    /**
     * Activity 彻底分离时释放引用并将挂起的权限请求以 `false` 结束。
     *
     * Releases the Activity reference and resolves pending permission requests with `false`.
     */
    override fun onDetachedFromActivity() {
        activityBinding?.removeRequestPermissionsResultListener(this)
        activityBinding = null
        activity = null
        completePendingPermissionResults(false)
    }

    /**
     * 处理 Android 13+ 通知权限弹窗的授权结果。
     *
     * Handles the runtime notification permission callback on Android 13+.
     *
     * @param requestCode 权限请求码 / Permission request code.
     * @param permissions 请求的权限数组 / Requested permission strings.
     * @param grantResults 授权结果数组 / Grant results corresponding to [permissions].
     * @return 若为本插件发起的请求则返回 `true` / `true` if handled by this plugin.
     */
    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray
    ): Boolean {
        if (requestCode == REQUEST_CODE_NOTIFICATIONS) {
            val granted = grantResults.isNotEmpty() &&
                grantResults[0] == PackageManager.PERMISSION_GRANTED
            completePendingPermissionResults(granted)
            return true
        }
        return false
    }

    /**
     * 统一完成所有挂起的通知权限请求回调。
     *
     * Completes all pending notification permission callbacks with [granted].
     *
     * @param granted 是否已获得通知权限 / Whether notification permission was granted.
     */
    private fun completePendingPermissionResults(granted: Boolean) {
        val callbacks = synchronized(permissionLock) {
            isRequestingNotificationPermission = false
            val snapshot = pendingPermissionResults.toList()
            pendingPermissionResults.clear()
            snapshot
        }
        for (callback in callbacks) {
            callback.success(granted)
        }
    }

    /**
     * 分发处理来自 Flutter 侧的方法通道调用。
     *
     * Dispatches incoming Flutter [MethodCall] invocations to native downloader operations.
     *
     * @param call 方法调用对象 / Incoming method call.
     * @param result 结果回调对象 / Result callback to return to Flutter.
     */
    override fun onMethodCall(call: MethodCall, result: Result) {
        when (call.method) {
            "configure" -> {
                val args = call.arguments as? Map<*, *>
                if (args != null) {
                    maxConcurrentTasks = ((args["maxConcurrentTasks"] as? Number)?.toInt() ?: 3).coerceIn(1, 16)
                    connectTimeoutMs = ((args["connectTimeoutMs"] as? Number)?.toInt() ?: 15000).coerceAtLeast(1000)
                    readTimeoutMs = ((args["readTimeoutMs"] as? Number)?.toInt() ?: 30000).coerceAtLeast(1000)
                    progressUpdateIntervalMs = ((args["progressUpdateIntervalMs"] as? Number)?.toLong() ?: 250L).coerceAtLeast(50L)
                    enableNotifications = args["enableNotifications"] as? Boolean ?: true
                    notificationChannelId = args["notificationChannelId"] as? String ?: "xue_hua_background_downloader"
                    notificationChannelName = args["notificationChannelName"] as? String ?: "Background Downloads"
                    userAgent = args["userAgent"] as? String ?: DEFAULT_USER_AGENT
                    autoResumeOnStartup = args["autoResumeOnStartup"] as? Boolean ?: false

                    val rawHeaders = args["defaultHeaders"] as? Map<*, *>
                    defaultHeaders = rawHeaders?.entries?.associate {
                        it.key.toString() to (it.value?.toString() ?: "")
                    } ?: emptyMap()

                    val rawMultipart = args["multipartConfig"] as? Map<*, *>
                    multipartConfig = MultipartConfigRecord.fromMap(rawMultipart)
                    maxTotalConnections = ((args["maxTotalConnections"] as? Number)?.toInt() ?: 12).coerceIn(1, 64)
                    connectionPool.updateMaxPermits(maxTotalConnections)
                    maxBytesPerSecond = ((args["maxBytesPerSecond"] as? Number)?.toLong() ?: 0L).coerceAtLeast(0L)
                    globalBandwidthLimiter.updateRate(maxBytesPerSecond)
                    bufferSizeBytes = ((args["bufferSizeBytes"] as? Number)?.toInt() ?: (64 * 1024)).coerceIn(8192, 1048576)
                    checkDiskSpace = args["checkDiskSpace"] as? Boolean ?: true
                    maxRedirects = ((args["maxRedirects"] as? Number)?.toInt() ?: 10).coerceIn(0, 30)
                }
                ensureNotificationChannel()
                scheduleQueue()
                result.success(null)
            }

            "getCapabilities" -> {
                val defaultDir = getDefaultDownloadDirectory().absolutePath
                result.success(
                    mapOf(
                        "platform" to "android",
                        "nativeEngine" to "HttpURLConnection + ForegroundService",
                        "supportsBackgroundExecution" to true,
                        "supportsPauseResume" to true,
                        "supportsSystemNotifications" to true,
                        "supportsPersistence" to true,
                        "supportsChecksumVerification" to true,
                        "supportsNetworkConstraints" to true,
                        "defaultDownloadDirectory" to defaultDir,
                        "taskStorePath" to getPersistenceFile().absolutePath,
                        "supportsMultipartDownload" to true,
                        "maxThreadsPerTask" to 16,
                        "supportsBandwidthThrottling" to true
                    )
                )
            }

            "requestNotificationPermission" -> {
                handleRequestNotificationPermission(result)
            }

            "enqueue" -> {
                val args = call.arguments as? Map<*, *>
                if (args == null) {
                    result.error("invalid_arguments", "Expected request map", null)
                    return
                }
                val record = createOrResetTaskFromRequest(args)
                scheduleQueue()
                result.success(synchronized(record) { record.toMap() })
            }

            "enqueueAll" -> {
                val args = call.arguments as? Map<*, *>
                val list = args?.get("requests") as? List<*> ?: emptyList<Any>()
                val created = mutableListOf<Map<String, Any?>>()
                for (item in list) {
                    val reqMap = item as? Map<*, *> ?: continue
                    val record = createOrResetTaskFromRequest(reqMap)
                    created.add(synchronized(record) { record.toMap() })
                }
                scheduleQueue()
                result.success(created)
            }

            "pause" -> {
                val taskId = call.argument<String>("taskId") ?: ""
                executeControlAsync(result) {
                    val updated = pauseInternal(taskId)
                    scheduleQueue()
                    updated?.let { synchronized(it) { it.toMap() } }
                }
            }

            "resume" -> {
                val taskId = call.argument<String>("taskId") ?: ""
                executeControlAsync(result) {
                    val updated = resumeInternal(taskId)
                    scheduleQueue()
                    updated?.let { synchronized(it) { it.toMap() } }
                }
            }

            "cancel" -> {
                val taskId = call.argument<String>("taskId") ?: ""
                val deletePartial = call.argument<Boolean>("deletePartialFile") ?: true
                val updated = cancelInternal(taskId, deletePartial)
                scheduleQueue()
                result.success(updated?.let { synchronized(it) { it.toMap() } })
            }

            "retry" -> {
                val taskId = call.argument<String>("taskId") ?: ""
                val updated = retryInternal(taskId)
                scheduleQueue()
                result.success(updated?.let { synchronized(it) { it.toMap() } })
            }

            "removeTask" -> {
                val taskId = call.argument<String>("taskId") ?: ""
                val deleteFile = call.argument<Boolean>("deleteFile") ?: false
                val removed = removeTaskInternal(taskId, deleteFile)
                scheduleQueue()
                result.success(removed)
            }

            "pauseAll" -> {
                val group = call.argument<String>("group")
                executeControlAsync(result) {
                    val affected = mutableListOf<Map<String, Any?>>()
                    for (record in tasks.values) {
                        if (group != null && record.group != group) continue
                        val status = synchronized(record) { record.status }
                        if (status == "queued" || status == "running") {
                            pauseInternal(record.taskId)?.let { rec ->
                                affected.add(synchronized(rec) { rec.toMap() })
                            }
                        }
                    }
                    scheduleQueue()
                    affected
                }
            }

            "resumeAll" -> {
                val group = call.argument<String>("group")
                executeControlAsync(result) {
                    val affected = mutableListOf<Map<String, Any?>>()
                    for (record in tasks.values) {
                        if (group != null && record.group != group) continue
                        val status = synchronized(record) { record.status }
                        if (status == "paused") {
                            resumeInternal(record.taskId)?.let { rec ->
                                affected.add(synchronized(rec) { rec.toMap() })
                            }
                        }
                    }
                    scheduleQueue()
                    affected
                }
            }

            "cancelAll" -> {
                val group = call.argument<String>("group")
                val deletePartial = call.argument<Boolean>("deletePartialFiles") ?: true
                val affected = mutableListOf<Map<String, Any?>>()
                for (record in tasks.values) {
                    if (group != null && record.group != group) continue
                    val status = synchronized(record) { record.status }
                    if (status == "queued" || status == "running" || status == "paused") {
                        cancelInternal(record.taskId, deletePartial)?.let { rec ->
                            affected.add(synchronized(rec) { rec.toMap() })
                        }
                    }
                }
                scheduleQueue()
                result.success(affected)
            }

            "clearCompleted" -> {
                val group = call.argument<String>("group")
                val deleteFiles = call.argument<Boolean>("deleteFiles") ?: false
                var count = 0
                val iterator = tasks.entries.iterator()
                while (iterator.hasNext()) {
                    val entry = iterator.next()
                    val record = entry.value
                    if (group != null && record.group != group) continue
                    val (status, savePath) = synchronized(record) { record.status to record.savePath }
                    if (status == "completed") {
                        if (deleteFiles) {
                            runCatching { File(savePath).delete() }
                        }
                        cancelTaskNotification(record.taskId)
                        iterator.remove()
                        count++
                    }
                }
                if (count > 0) {
                    persistTasks()
                }
                result.success(count)
            }

            "getTask" -> {
                val taskId = call.argument<String>("taskId") ?: ""
                result.success(tasks[taskId]?.let { synchronized(it) { it.toMap() } })
            }

            "getAllTasks" -> {
                val group = call.argument<String>("group")
                val list = tasks.values
                    .filter { group == null || it.group == group }
                    .sortedByDescending { it.createdAtMs }
                    .map { synchronized(it) { it.toMap() } }
                result.success(list)
            }

            else -> result.notImplemented()
        }
    }

    /**
     * 请求 Android 13+ 系统通知权限，并合并并发重复请求。
     *
     * Requests `POST_NOTIFICATIONS` permission on Android 13+ while coalescing concurrent callers.
     *
     * @param result Flutter 回调对象 / Flutter [Result] callback.
     */
    private fun handleRequestNotificationPermission(result: Result) {
        if (sdkIntProvider() < Build.VERSION_CODES.TIRAMISU) {
            result.success(true)
            return
        }
        val granted = applicationContext.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) ==
            PackageManager.PERMISSION_GRANTED
        if (granted) {
            result.success(true)
            return
        }
        val currentActivity = activity
        if (currentActivity == null) {
            result.success(false)
            return
        }
        val shouldLaunchSystemPrompt = synchronized(permissionLock) {
            pendingPermissionResults.add(result)
            if (isRequestingNotificationPermission) {
                false
            } else {
                isRequestingNotificationPermission = true
                true
            }
        }
        if (shouldLaunchSystemPrompt) {
            try {
                currentActivity.requestPermissions(
                    arrayOf(Manifest.permission.POST_NOTIFICATIONS),
                    REQUEST_CODE_NOTIFICATIONS
                )
            } catch (_: Throwable) {
                completePendingPermissionResults(false)
            }
        }
    }

    /**
     * 根据请求映射创建或重置一个 [TaskRecord] 并持久化入队。
     *
     * Creates or resets a [TaskRecord] from a request map and persists it in queued state.
     *
     * @param args 请求参数映射 / Download request argument map.
     * @return 创建后的任务记录 / Newly created [TaskRecord].
     */
    private fun createOrResetTaskFromRequest(args: Map<*, *>): TaskRecord {
        val url = (args["url"] as? String ?: "").trim()
        val rawTaskId = (args["taskId"] as? String)?.trim()
        val taskId = if (!rawTaskId.isNullOrEmpty()) rawTaskId else UUID.randomUUID().toString()

        val rawSaveDir = (args["saveDirectory"] as? String)?.trim()
        val saveDirFile = if (!rawSaveDir.isNullOrEmpty()) {
            File(rawSaveDir)
        } else {
            getDefaultDownloadDirectory()
        }
        if (!saveDirFile.exists()) {
            saveDirFile.mkdirs()
        }

        val rawFileName = (args["fileName"] as? String)?.trim()
        val resolvedFileName = if (!rawFileName.isNullOrEmpty()) {
            sanitizeFileName(rawFileName)
        } else {
            inferFileNameFromUrl(url)
        }

        val conflictResolution = args["conflictResolution"] as? String ?: "overwrite"
        val finalFile = resolveDestinationFile(saveDirFile, resolvedFileName, conflictResolution)

        val mergedHeaders = mutableMapOf<String, String>()
        mergedHeaders.putAll(defaultHeaders)
        (args["headers"] as? Map<*, *>)?.forEach { (k, v) ->
            if (k != null && v != null) {
                mergedHeaders[k.toString()] = v.toString()
            }
        }

        val metadata = mutableMapOf<String, String>()
        (args["metadata"] as? Map<*, *>)?.forEach { (k, v) ->
            if (k != null && v != null) {
                metadata[k.toString()] = v.toString()
            }
        }

        val notifMap = args["notificationConfig"] as? Map<*, *>
        val notifConfig = NotificationConfigRecord(
            enabled = notifMap?.get("enabled") as? Boolean ?: true,
            title = notifMap?.get("title") as? String,
            runningBody = notifMap?.get("runningBody") as? String,
            completedBody = notifMap?.get("completedBody") as? String,
            failedBody = notifMap?.get("failedBody") as? String,
            showProgress = notifMap?.get("showProgress") as? Boolean ?: true
        )

        val requestMultipart = (args["multipartConfig"] as? Map<*, *>)?.let {
            MultipartConfigRecord.fromMap(it)
        }
        val reqMaxBytesPerSec = (args["maxBytesPerSecond"] as? Number)?.toLong()?.coerceAtLeast(0L)
        val reqRetryBaseDelayMs = (args["retryBaseDelayMs"] as? Number)?.toLong()?.coerceAtLeast(100L)
        val reqExpectedFileSize = (args["expectedFileSize"] as? Number)?.toLong()?.takeIf { it > 0L }

        val now = System.currentTimeMillis()
        val previous = tasks[taskId]
        retireWorker(taskId, deletePartial = true)
        if (previous != null && previous.savePath != finalFile.absolutePath) {
            runCatching { File("${previous.savePath}.part").delete() }
            deleteSidecarFiles(previous.savePath)
        }
        runCatching { File("${finalFile.absolutePath}.part").delete() }
        deleteSidecarFiles(finalFile.absolutePath)

        val record = TaskRecord(
            taskId = taskId,
            url = url,
            saveDirectory = saveDirFile.absolutePath,
            fileName = finalFile.name,
            savePath = finalFile.absolutePath,
            status = "queued",
            group = args["group"] as? String ?: "default",
            priority = args["priority"] as? String ?: "normal",
            conflictResolution = conflictResolution,
            method = args["method"] as? String ?: "GET",
            postBody = args["postBody"] as? String,
            downloadedBytes = 0L,
            totalBytes = reqExpectedFileSize ?: -1L,
            progress = 0.0,
            bytesPerSecond = 0.0,
            estimatedRemainingMs = -1L,
            retryCount = 0,
            maxRetries = ((args["maxRetries"] as? Number)?.toInt() ?: 2).coerceAtLeast(0),
            supportsResume = args["allowPause"] as? Boolean ?: true,
            allowPause = args["allowPause"] as? Boolean ?: true,
            requiresUnmeteredNetwork = args["requiresUnmeteredNetwork"] as? Boolean ?: false,
            expectedChecksum = (args["expectedChecksum"] as? String)?.trim()?.takeIf { it.isNotEmpty() },
            checksumAlgorithm = args["checksumAlgorithm"] as? String ?: "sha256",
            computedChecksum = null,
            mimeType = null,
            eTag = null,
            lastModified = null,
            error = null,
            createdAtMs = now,
            updatedAtMs = now,
            completedAtMs = null,
            headers = mergedHeaders,
            metadata = metadata,
            notificationConfig = notifConfig,
            multipartConfig = requestMultipart,
            maxBytesPerSecond = reqMaxBytesPerSec,
            retryBaseDelayMs = reqRetryBaseDelayMs,
            expectedFileSize = reqExpectedFileSize
        )

        tasks[taskId] = record
        persistTasks()
        emitTaskUpdate(record)
        return record
    }

    /**
     * 暂停指定任务并等待在途工作线程与分片线程安全退出后落盘检查点。
     *
     * Pauses a task, waits for all in-flight worker/chunk threads to exit, and syncs accurate progress.
     *
     * @param taskId 目标任务 ID / Target task identifier.
     * @return 更新后的任务记录，不存在时返回 `null` / Updated [TaskRecord], or `null` if not found.
     */
    private fun pauseInternal(taskId: String): TaskRecord? {
        val record = tasks[taskId] ?: return null
        synchronized(record) {
            if (record.status != "running" && record.status != "queued") {
                return record
            }
            record.status = "paused"
            record.bytesPerSecond = 0.0
            record.estimatedRemainingMs = -1L
            record.activeChunkCount = 0
            record.updatedAtMs = System.currentTimeMillis()
        }
        val control = activeWorkers[taskId]
        control?.pause()
        if (control != null) {
            val exited = control.awaitExit(5000L)
            if (exited) {
                synchronized(queueLock) {
                    activeWorkers.remove(taskId, control)
                }
            } else {
                retireWorker(taskId, deletePartial = false)
            }
        }
        val stillPaused = synchronized(record) {
            if (tasks[taskId] !== record || record.status != "paused") {
                false
            } else {
                syncDownloadedBytesFromDiskLocked(record)
                for (chunk in record.chunks) {
                    if (chunk.status == "running") {
                        chunk.status = "paused"
                    }
                }
                record.activeChunkCount = 0
                record.updatedAtMs = System.currentTimeMillis()
                true
            }
        }
        if (!stillPaused) {
            return tasks[taskId]
        }
        persistTasks()
        emitTaskUpdate(record)
        updateTaskNotification(record)
        return record
    }

    /**
     * 恢复已暂停或失败的任务并重新入队。
     *
     * Resumes a paused or failed task and re-enqueues it for scheduling.
     *
     * @param taskId 目标任务 ID / Target task identifier.
     * @return 更新后的任务记录，不存在时返回 `null` / Updated [TaskRecord], or `null` if not found.
     */
    private fun resumeInternal(taskId: String): TaskRecord? {
        val record = tasks[taskId] ?: return null
        val stale = activeWorkers[taskId]
        if (stale != null) {
            stale.cancel()
            val exited = stale.awaitExit(3000L)
            if (exited) {
                activeWorkers.remove(taskId, stale)
            } else {
                retireWorker(taskId, deletePartial = false)
            }
        }
        synchronized(record) {
            if (tasks[taskId] !== record) {
                return null
            }
            if (record.status != "paused" && record.status != "failed") {
                return record
            }
            syncDownloadedBytesFromDiskLocked(record)
            record.status = "queued"
            record.error = null
            record.activeChunkCount = 0
            record.updatedAtMs = System.currentTimeMillis()
        }
        persistTasks()
        emitTaskUpdate(record)
        return record
    }

    /**
     * 取消指定任务并按需删除 `.part` 与 `.part.meta` 临时文件。
     *
     * Cancels a task and optionally deletes `.part` and `.part.meta` temporary files.
     *
     * @param taskId 目标任务 ID / Target task identifier.
     * @param deletePartialFile 是否删除临时文件 / Whether to delete partial and sidecar metadata files.
     * @return 更新后的任务记录，不存在时返回 `null` / Updated [TaskRecord], or `null` if not found.
     */
    private fun cancelInternal(taskId: String, deletePartialFile: Boolean): TaskRecord? {
        val record = tasks[taskId] ?: return null
        synchronized(record) {
            if (record.status == "completed" || record.status == "canceled") {
                return record
            }
            record.status = "canceled"
            record.bytesPerSecond = 0.0
            record.estimatedRemainingMs = -1L
            record.activeChunkCount = 0
            record.updatedAtMs = System.currentTimeMillis()
            if (deletePartialFile) {
                record.downloadedBytes = 0L
                record.progress = 0.0
                record.isMultipart = false
                record.chunkCount = 1
                record.chunks.clear()
            }
        }
        retireWorker(taskId, deletePartial = deletePartialFile)
        if (deletePartialFile) {
            runCatching { File("${record.savePath}.part").delete() }
            deleteSidecarFiles(record.savePath)
        }
        cancelTaskNotification(taskId)
        persistTasks()
        emitTaskUpdate(record)
        return record
    }

    /**
     * 重试失败或已取消的任务（保留合法断点或清理损坏状态）。
     *
     * Retries a failed or canceled task, reusing valid partial state when `allowPause` is enabled.
     *
     * @param taskId 目标任务 ID / Target task identifier.
     * @return 更新后的任务记录，不存在时返回 `null` / Updated [TaskRecord], or `null` if not found.
     */
    private fun retryInternal(taskId: String): TaskRecord? {
        val record = tasks[taskId] ?: return null
        retireWorker(taskId, deletePartial = false)
        synchronized(record) {
            val partFile = File("${record.savePath}.part")
            if (partFile.exists() && record.allowPause) {
                syncDownloadedBytesFromDiskLocked(record)
            } else {
                runCatching { partFile.delete() }
                deleteSidecarFiles(record.savePath)
                record.downloadedBytes = 0L
                record.progress = 0.0
                record.eTag = null
                record.lastModified = null
                record.isMultipart = false
                record.chunkCount = 1
                record.chunks.clear()
            }
            record.status = "queued"
            record.retryCount = 0
            record.error = null
            record.bytesPerSecond = 0.0
            record.estimatedRemainingMs = -1L
            record.activeChunkCount = 0
            record.updatedAtMs = System.currentTimeMillis()
        }
        persistTasks()
        emitTaskUpdate(record)
        return record
    }

    /**
     * 从任务存储中移除指定任务并清理临时文件。
     *
     * Removes a task from memory and persistent storage, cleaning up temporary files.
     *
     * @param taskId 目标任务 ID / Target task identifier.
     * @param deleteFile 是否同时删除最终目标文件 / Whether to delete the final destination file.
     * @return 若任务存在并被移除则返回 `true` / `true` if removed.
     */
    private fun removeTaskInternal(taskId: String, deleteFile: Boolean): Boolean {
        retireWorker(taskId, deletePartial = true)
        val removed = tasks.remove(taskId) ?: return false
        runCatching { File("${removed.savePath}.part").delete() }
        deleteSidecarFiles(removed.savePath)
        if (deleteFile) {
            runCatching { File(removed.savePath).delete() }
        }
        cancelTaskNotification(taskId)
        persistTasks()
        return true
    }

    /**
     * 将指定任务的活跃工作线程移入退出跟踪表并触发取消，防止旧线程退出前被新线程并发操作同一临时文件。
     *
     * Retires an active worker into [exitingWorkers] and triggers cancellation so a new worker
     * cannot start concurrently on the same `.part` file before the old worker exits.
     *
     * @param taskId 任务唯一标识符 / Unique task identifier.
     * @param deletePartial 旧线程退出时是否需要删除 `.part` 与 `.part.meta` / Whether the exiting worker should delete `.part` and `.part.meta` upon exit.
     */
    private fun retireWorker(taskId: String, deletePartial: Boolean) {
        val active: WorkerControl?
        val existingExiting: List<WorkerControl>
        synchronized(queueLock) {
            active = activeWorkers.remove(taskId)
            existingExiting = exitingWorkers[taskId]?.toList().orEmpty()
            if (active != null && !active.isExited()) {
                exitingWorkers.getOrPut(taskId) { mutableSetOf() }.add(active)
            }
        }
        active?.cancel(deletePartial = deletePartial)
        for (old in existingExiting) {
            if (old !== active) {
                old.cancel(deletePartial = deletePartial)
            }
        }
        if (active != null && active.isExited()) {
            synchronized(queueLock) {
                val set = exitingWorkers[taskId]
                if (set != null) {
                    set.remove(active)
                    if (set.isEmpty()) {
                        exitingWorkers.remove(taskId)
                    }
                }
            }
        }
    }

    /**
     * 根据全局任务并发上限调度待执行的排队任务（按任务数而非分片数计数）。
     *
     * Schedules queued tasks up to `maxConcurrentTasks` (counted by tasks, not chunks).
     */
    internal fun scheduleQueue() {
        synchronized(queueLock) {
            if (isDetached) {
                updateForegroundServiceState()
                return
            }
            val exitingCount = exitingWorkers.values.sumOf { it.size }
            val runningCount = activeWorkers.size + exitingCount
            val availableSlots = maxConcurrentTasks - runningCount
            if (availableSlots <= 0) {
                updateForegroundServiceState()
                return
            }

            val candidates = tasks.values
                .filter {
                    synchronized(it) { it.status == "queued" } &&
                        !activeWorkers.containsKey(it.taskId) &&
                        !exitingWorkers.containsKey(it.taskId)
                }
                .sortedWith(
                    compareByDescending<TaskRecord> { priorityLevel(it.priority) }
                        .thenBy { it.createdAtMs }
                )
                .take(availableSlots)

            for (record in candidates) {
                synchronized(record) {
                    record.status = "running"
                    record.updatedAtMs = System.currentTimeMillis()
                }
                emitTaskUpdate(record)
                val control = WorkerControl()
                activeWorkers[record.taskId] = control
                control.future = getWorkerPool().submit {
                    executeDownload(record, control)
                }
            }
            updateForegroundServiceState()
        }
    }

    /**
     * 执行单个下载任务的完整生命周期：冲突处理、网络检查、探测/分片/单流调度、重试与清理。
     *
     * Executes the full lifecycle of a download task including conflict resolution, network checks,
     * multipart probing/execution or single-stream fallback, retries, and cleanup.
     *
     * @param record 目标任务记录 / Target [TaskRecord].
     * @param control 任务生命周期控制句柄 / Lifecycle [WorkerControl] for pause/cancel.
     */
    private fun executeDownload(record: TaskRecord, control: WorkerControl) {
        try {
            val targetFile = File(record.savePath)
            targetFile.parentFile?.mkdirs()

            if (targetFile.exists()) {
                when (record.conflictResolution) {
                    "skip" -> {
                        val existingLen = targetFile.length()
                        synchronized(record) {
                            record.downloadedBytes = existingLen
                            record.totalBytes = existingLen
                            record.progress = 1.0
                            record.bytesPerSecond = 0.0
                            record.estimatedRemainingMs = 0L
                            record.activeChunkCount = 0
                            record.status = "completed"
                            val now = System.currentTimeMillis()
                            record.updatedAtMs = now
                            record.completedAtMs = now
                        }
                        finishWorker(record)
                        return
                    }
                    "fail" -> {
                        failTask(
                            record,
                            code = "file_exists",
                            message = "Destination file already exists at ${record.savePath}",
                            httpStatus = null,
                            recoverable = false
                        )
                        return
                    }
                    "uniqueName" -> {
                        val unique = resolveDestinationFile(
                            File(record.saveDirectory),
                            record.fileName,
                            "uniqueName"
                        )
                        synchronized(record) {
                            record.fileName = unique.name
                            record.savePath = unique.absolutePath
                        }
                    }
                }
            }

            // 提前按 expectedFileSize 检查磁盘空间 / Early disk space check if expectedFileSize is set
            val expectedSize = record.expectedFileSize
            if (checkDiskSpace && expectedSize != null && expectedSize > 0L) {
                val partFile = File("${record.savePath}.part")
                val existingLen = if (partFile.exists()) partFile.length() else 0L
                val required = max(0L, expectedSize - existingLen)
                if (!hasEnoughDiskSpace(File(record.saveDirectory), required)) {
                    failTask(
                        record,
                        code = "insufficient_storage",
                        message = "Insufficient disk space: required $required bytes",
                        httpStatus = null,
                        recoverable = false
                    )
                    return
                }
            }

            var attempt = 0
            val effectiveMp = record.multipartConfig ?: multipartConfig
            val taskRetryBase = record.retryBaseDelayMs ?: effectiveMp.retryBaseDelayMs
            while (!control.isStopped()) {
                if (record.requiresUnmeteredNetwork && !isUnmeteredNetworkAvailable()) {
                    failTask(
                        record,
                        code = "unmetered_network_required",
                        message = "Active connection is metered or unavailable while requiresUnmeteredNetwork is enabled.",
                        httpStatus = null,
                        recoverable = true
                    )
                    return
                }

                val outcome = performDownloadAttempt(record, control, effectiveMp)
                if (outcome.completed || control.isStopped()) {
                    return
                }

                if (outcome.recoverable && attempt < record.maxRetries) {
                    attempt++
                    synchronized(record) {
                        record.retryCount = attempt
                        record.updatedAtMs = System.currentTimeMillis()
                    }
                    emitTaskUpdate(record)
                    val delayMs = min(
                        effectiveMp.retryMaxDelayMs,
                        taskRetryBase * (1L shl min(attempt - 1, 10))
                    )
                    sleepInterruptibly(delayMs, control)
                    continue
                } else {
                    failTask(
                        record,
                        code = outcome.errorCode ?: "network_error",
                        message = outcome.errorMessage ?: "Download failed",
                        httpStatus = outcome.httpStatus,
                        recoverable = outcome.recoverable
                    )
                    return
                }
            }
        } finally {
            control.markExited()
            synchronized(queueLock) {
                activeWorkers.remove(record.taskId, control)
                val exitingSet = exitingWorkers[record.taskId]
                if (exitingSet != null) {
                    exitingSet.remove(control)
                    if (exitingSet.isEmpty()) {
                        exitingWorkers.remove(record.taskId)
                    }
                }
            }
            if (!isDetached) {
                scheduleQueue()
            }
        }
    }

    /**
     * 执行单次下载尝试：判断分片/续传/探测并路由至分片引擎或单流下载。
     *
     * Performs a single download attempt, routing between multipart resumption, probing,
     * parallel chunk downloading, or single-stream execution.
     *
     * @param record 目标任务记录 / Target [TaskRecord].
     * @param control 任务生命周期控制句柄 / Lifecycle [WorkerControl].
     * @param mp 生效的分片配置 / Effective [MultipartConfigRecord].
     * @return 本次尝试的执行结果 / [AttemptOutcome] describing completion or error.
     */
    private fun performDownloadAttempt(
        record: TaskRecord,
        control: WorkerControl,
        mp: MultipartConfigRecord
    ): AttemptOutcome {
        val partFile = File("${record.savePath}.part")
        val canUseMultipart = mp.enabled &&
            mp.threadsPerTask > 1 &&
            record.method.equals("GET", ignoreCase = true)

        if (!canUseMultipart) {
            return performSingleStreamAttempt(record, control, existingConnection = null)
        }

        // 1. 断点续传检测：若 .part 与合法 .part.meta 同时存在，直接恢复分片状态跳过探测
        if (record.allowPause && partFile.exists()) {
            val sidecar = readSidecarMetadata(record.savePath)
            if (sidecar != null && sidecar.isValidFor(record.url)) {
                return executeMultipartWithState(
                    record = record,
                    control = control,
                    mp = mp,
                    initialState = sidecar,
                    allowResetOnChange = true
                )
            }
        }

        // 2. 新任务探测 / Probe server for Range support
        val probe = probeServerForMultipart(record, control, mp)
        if (control.isStopped()) {
            probe.reusableConnection?.disconnect()
            if (probe.holdsConnectionPermit) connectionPool.release()
            return AttemptOutcome(completed = false, recoverable = true)
        }

        when (probe.action) {
            ProbeAction.USE_MULTIPART -> {
                val totalBytes = probe.totalBytes
                val plannedChunks = planChunks(totalBytes, mp)
                if (plannedChunks.size < 2) {
                    return performSingleStreamAttempt(record, control, existingConnection = null)
                }
                val state = SidecarMetadata(
                    version = 1,
                    url = record.url,
                    totalBytes = totalBytes,
                    eTag = probe.eTag,
                    lastModified = probe.lastModified,
                    chunks = plannedChunks
                )
                synchronized(record) {
                    record.mimeType = probe.mimeType ?: record.mimeType
                    record.eTag = probe.eTag ?: record.eTag
                    record.lastModified = probe.lastModified ?: record.lastModified
                    record.totalBytes = totalBytes
                    record.supportsResume = record.allowPause
                }
                return executeMultipartWithState(
                    record = record,
                    control = control,
                    mp = mp,
                    initialState = state,
                    allowResetOnChange = true
                )
            }

            ProbeAction.REUSE_SINGLE_STREAM -> {
                // 直接复用 200 OK 响应流，禁止重复发送第二次 GET
                return performSingleStreamAttempt(
                    record = record,
                    control = control,
                    existingConnection = probe.reusableConnection,
                    alreadyHoldsPermit = probe.holdsConnectionPermit
                )
            }

            ProbeAction.FALLBACK_SINGLE_STREAM -> {
                return performSingleStreamAttempt(record, control, existingConnection = null)
            }

            ProbeAction.FAIL -> {
                return AttemptOutcome(
                    completed = false,
                    recoverable = probe.recoverable,
                    errorCode = probe.errorCode ?: "multipart_not_supported",
                    errorMessage = probe.errorMessage ?: "Server does not support multipart range requests",
                    httpStatus = probe.httpStatus
                )
            }
        }
    }

    /**
     * 按配置策略（`rangeGet` / `headFirst` / `headOnly`）探测远端服务端是否支持字节范围分片。
     *
     * Probes the remote server for byte-range support according to [MultipartConfigRecord.probeStrategy].
     *
     * @param record 目标任务记录 / Target [TaskRecord].
     * @param control 任务生命周期控制句柄 / Lifecycle [WorkerControl].
     * @param mp 生效的分片配置 / Effective [MultipartConfigRecord].
     * @return 探测决策结果 / [ProbeResult] determining next execution path.
     */
    private fun probeServerForMultipart(
        record: TaskRecord,
        control: WorkerControl,
        mp: MultipartConfigRecord
    ): ProbeResult {
        if (mp.probeStrategy == "headFirst" || mp.probeStrategy == "headOnly") {
            val headOutcome = probeViaHead(record, control, mp)
            if (headOutcome != null) {
                return headOutcome
            }
            if (mp.probeStrategy == "headOnly") {
                return if (mp.fallbackToSingleStream) {
                    ProbeResult(action = ProbeAction.FALLBACK_SINGLE_STREAM)
                } else {
                    ProbeResult(
                        action = ProbeAction.FAIL,
                        recoverable = false,
                        errorCode = "multipart_not_supported",
                        errorMessage = "Server HEAD response does not advertise byte-range support"
                    )
                }
            }
        }
        return probeViaRangeGet(record, control, mp)
    }

    /**
     * 通过 `HEAD` 请求探测服务端 Range 能力。
     *
     * Probes server byte-range support via an HTTP `HEAD` request.
     *
     * @param record 目标任务记录 / Target [TaskRecord].
     * @param control 任务控制句柄 / Lifecycle [WorkerControl].
     * @param mp 生效的分片配置 / Effective [MultipartConfigRecord].
     * @return 若可明确决策则返回 [ProbeResult]；需降级 `rangeGet` 时返回 `null` / Decision [ProbeResult], or `null` to fall back to `rangeGet`.
     */
    private fun probeViaHead(
        record: TaskRecord,
        control: WorkerControl,
        mp: MultipartConfigRecord
    ): ProbeResult? {
        if (!connectionPool.acquire(control, ::isDetached)) {
            return ProbeResult(action = ProbeAction.FAIL, recoverable = true)
        }
        var conn: HttpURLConnection? = null
        try {
            conn = openHttpConnectionWithRedirects(
                urlString = record.url,
                method = "HEAD",
                headers = record.headers,
                extraHeaders = emptyMap(),
                postBody = null,
                control = control
            )
            if (control.isStopped()) {
                return ProbeResult(action = ProbeAction.FAIL, recoverable = true)
            }
            val status = conn.responseCode
            if (status == 405 || status == 501 || status == 403) {
                return null
            }
            if (status !in 200..299) {
                val recoverable = status == 408 || status == 429 || status in 500..599
                return ProbeResult(
                    action = ProbeAction.FAIL,
                    recoverable = recoverable,
                    errorCode = "http_error",
                    errorMessage = "HTTP $status ${conn.responseMessage ?: ""}".trim(),
                    httpStatus = status
                )
            }
            val acceptRanges = conn.getHeaderField("Accept-Ranges") ?: ""
            val contentLength = conn.contentLengthLong
            if (!acceptRanges.contains("bytes", ignoreCase = true) || contentLength <= 0L) {
                return null
            }
            val eTag = conn.getHeaderField("ETag")?.takeIf { it.isNotEmpty() }
            val lastMod = conn.getHeaderField("Last-Modified")?.takeIf { it.isNotEmpty() }
            val mime = conn.contentType
            if (contentLength < mp.minFileSizeBytes || planChunks(contentLength, mp).size < 2) {
                return ProbeResult(action = ProbeAction.FALLBACK_SINGLE_STREAM)
            }
            return ProbeResult(
                action = ProbeAction.USE_MULTIPART,
                totalBytes = contentLength,
                eTag = eTag,
                lastModified = lastMod,
                mimeType = mime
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
            if (conn != null) {
                control.unregisterConnection(conn)
                runCatching { conn.disconnect() }
            }
            connectionPool.release()
        }
    }

    /**
     * 通过 `GET` + `Range: bytes=0-0` 探测服务端 Range 能力，并在收到 `200 OK` 时直接复用连接流。
     *
     * Probes server byte-range support using `GET` with `Range: bytes=0-0`, reusing the stream on `200 OK`.
     *
     * @param record 目标任务记录 / Target [TaskRecord].
     * @param control 任务控制句柄 / Lifecycle [WorkerControl].
     * @param mp 生效的分片配置 / Effective [MultipartConfigRecord].
     * @return 探测决策结果 / [ProbeResult] specifying multipart, stream reuse, fallback, or failure.
     */
    private fun probeViaRangeGet(
        record: TaskRecord,
        control: WorkerControl,
        mp: MultipartConfigRecord
    ): ProbeResult {
        if (!connectionPool.acquire(control, ::isDetached)) {
            return ProbeResult(action = ProbeAction.FAIL, recoverable = true)
        }
        var conn: HttpURLConnection? = null
        var handoffOwnership = false
        try {
            conn = openHttpConnectionWithRedirects(
                urlString = record.url,
                method = "GET",
                headers = record.headers,
                extraHeaders = mapOf("Range" to "bytes=0-0"),
                postBody = null,
                control = control
            )
            if (control.isStopped()) {
                return ProbeResult(action = ProbeAction.FAIL, recoverable = true)
            }
            val status = conn.responseCode
            if (status == HttpURLConnection.HTTP_PARTIAL) {
                val contentRange = conn.getHeaderField("Content-Range")
                val totalBytes = parseTotalFromContentRange(contentRange)
                val eTag = conn.getHeaderField("ETag")?.takeIf { it.isNotEmpty() }
                val lastMod = conn.getHeaderField("Last-Modified")?.takeIf { it.isNotEmpty() }
                val mime = conn.contentType
                runCatching {
                    conn.inputStream.use { stream ->
                        val tiny = ByteArray(16)
                        stream.read(tiny)
                    }
                }
                if (totalBytes <= 0L) {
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
                if (totalBytes < mp.minFileSizeBytes || planChunks(totalBytes, mp).size < 2) {
                    return ProbeResult(action = ProbeAction.FALLBACK_SINGLE_STREAM)
                }
                return ProbeResult(
                    action = ProbeAction.USE_MULTIPART,
                    totalBytes = totalBytes,
                    eTag = eTag,
                    lastModified = lastMod,
                    mimeType = mime
                )
            }

            if (status == HttpURLConnection.HTTP_OK) {
                if (!mp.fallbackToSingleStream) {
                    return ProbeResult(
                        action = ProbeAction.FAIL,
                        recoverable = false,
                        errorCode = "multipart_not_supported",
                        errorMessage = "Server ignored Range header and returned HTTP 200"
                    )
                }
                handoffOwnership = true
                return ProbeResult(
                    action = ProbeAction.REUSE_SINGLE_STREAM,
                    reusableConnection = conn,
                    holdsConnectionPermit = true
                )
            }

            if (status == 416) {
                return if (mp.fallbackToSingleStream) {
                    ProbeResult(action = ProbeAction.FALLBACK_SINGLE_STREAM)
                } else {
                    ProbeResult(
                        action = ProbeAction.FAIL,
                        recoverable = false,
                        errorCode = "multipart_not_supported",
                        errorMessage = "HTTP 416 Range Not Satisfiable",
                        httpStatus = 416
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
            if (!handoffOwnership) {
                if (conn != null) {
                    control.unregisterConnection(conn)
                    runCatching { conn.disconnect() }
                }
                connectionPool.release()
            }
        }
    }

    /**
     * 使用给定的分片元数据执行多线程分片下载、并发 `FileChannel` 写入、检查点落盘与收尾校验。
     *
     * Executes parallel multipart download using [initialState], concurrent `FileChannel` positional writes,
     * periodic sidecar checkpointing, and post-download verification.
     *
     * @param record 目标任务记录 / Target [TaskRecord].
     * @param control 任务生命周期控制句柄 / Lifecycle [WorkerControl].
     * @param mp 生效的分片配置 / Effective [MultipartConfigRecord].
     * @param initialState 初始或恢复的分片元数据 / Initial or resumed [SidecarMetadata].
     * @param allowResetOnChange 当检测到远端 ETag/文件变更时是否允许自动重置重下一次 / Whether to auto-reset once on remote file change.
     * @return 本次分片下载执行结果 / [AttemptOutcome].
     */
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
        if (checkDiskSpace && totalBytes > 0L) {
            val existingLen = if (partFile.exists()) partFile.length() else 0L
            val required = max(0L, totalBytes - existingLen)
            if (!hasEnoughDiskSpace(File(record.saveDirectory), required)) {
                return AttemptOutcome(
                    completed = false,
                    recoverable = false,
                    errorCode = "insufficient_storage",
                    errorMessage = "Insufficient disk space: required $required bytes"
                )
            }
        }

        // 预分配 .part 文件 / Preallocate .part file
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
        val validator = initialState.eTag ?: initialState.lastModified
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
        writeSidecarMetadata(record.savePath, currentState)
        emitTaskUpdate(record)

        // 若所有分片均已完成，直接进入校验与重命名 / Skip network if all chunks are already completed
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

            try {
                val channel = raf.channel
                val subFutures = mutableListOf<Future<*>>()

                for (workerIdx in 0 until workerCount) {
                    val future = getWorkerPool().submit {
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

                            val chunkOutcome = downloadSingleChunk(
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
                                        if (elapsed >= progressUpdateIntervalMs) {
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
                                        synchronized(record) {
                                            record.downloadedBytes = totalNow
                                            record.progress = progress
                                            record.bytesPerSecond = smoothedSpeed
                                            record.estimatedRemainingMs = remainingMs
                                            record.activeChunkCount = activeChunkCounter.get()
                                            record.chunks.clear()
                                            synchronized(metaWriteLock) {
                                                record.chunks.addAll(chunks.map { it.copy() })
                                            }
                                            record.updatedAtMs = now
                                        }
                                        emitTaskUpdate(record)
                                        updateTaskNotification(record)
                                    }
                                    if (shouldFlushMeta) {
                                        synchronized(metaWriteLock) {
                                            writeSidecarMetadata(record.savePath, currentState)
                                        }
                                    }
                                }
                            )

                            activeChunkCounter.decrementAndGet()
                            synchronized(metaWriteLock) {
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
                                writeSidecarMetadata(record.savePath, currentState)
                            }
                            synchronized(record) {
                                record.activeChunkCount = activeChunkCounter.get()
                                record.downloadedBytes = totalDownloadedAtomic.get()
                                record.chunks.clear()
                                synchronized(metaWriteLock) {
                                    record.chunks.addAll(chunks.map { it.copy() })
                                }
                                record.updatedAtMs = System.currentTimeMillis()
                            }
                        }
                    }
                    control.registerSubFuture(future)
                    subFutures.add(future)
                }

                // 等待所有分片线程退出后再关闭 FileChannel / Wait for all chunk workers before closing FileChannel
                for (future in subFutures) {
                    runCatching { future.get() }
                    control.unregisterSubFuture(future)
                }
                runCatching { channel.force(false) }
            } finally {
                runCatching { raf.close() }
                if (control.shouldDeletePartialOnExit()) {
                    runCatching { partFile.delete() }
                    deleteSidecarFiles(record.savePath)
                } else {
                    synchronized(metaWriteLock) {
                        for (c in chunks) {
                            if (c.status == "running") {
                                c.status = if (control.isStopped()) "paused" else "pending"
                            }
                        }
                        val shouldPersistMeta = tasks[record.taskId] === record &&
                            !remoteChanged.get() &&
                            synchronized(record) { record.status != "canceled" } &&
                            partFile.exists()
                        if (shouldPersistMeta) {
                            writeSidecarMetadata(record.savePath, currentState)
                        }
                    }
                }
            }

            if (control.isStopped()) {
                return AttemptOutcome(completed = false, recoverable = true)
            }

            if (remoteChanged.get()) {
                runCatching { partFile.delete() }
                deleteSidecarFiles(record.savePath)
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

        // 所有分片完成后执行校验与原子重命名 / Verify checksum and rename to final destination
        return finalizeCompletedPartFile(record, partFile, totalBytes)
    }

    /**
     * 下载单个分片区间并执行分片级指数退避重试、一致性校验与边界保护。
     *
     * Downloads a single chunk byte range with per-chunk exponential backoff retries,
     * `If-Range`/`ETag` consistency verification, and strict byte-boundary clamping.
     *
     * @param record 任务记录 / Parent [TaskRecord].
     * @param control 任务生命周期控制句柄 / Lifecycle [WorkerControl].
     * @param mp 生效的分片配置 / Effective [MultipartConfigRecord].
     * @param chunk 当前分片状态记录 / Target [ChunkRecord].
     * @param channel 目标 `.part` 文件的线程安全 [FileChannel] / Shared [FileChannel] for positional writes.
     * @param expectedTotalBytes 期望的完整文件总字节数 / Expected total file size in bytes.
     * @param expectedETag 探测阶段记录的 `ETag` / Expected `ETag` from probe.
     * @param expectedLastModified 探测阶段记录的 `Last-Modified` / Expected `Last-Modified` from probe.
     * @param validator 发送 `If-Range` 使用的验证器 / Validator for `If-Range` header.
     * @param taskLimiter 可选单任务限速器 / Optional per-task [BandwidthLimiter].
     * @param abortFlag 任务级分片中止标志 / Shared abort flag across chunks.
     * @param onBytesWritten 写入字节后的聚合进度回调 / Callback invoked with newly written byte delta.
     * @return 分片执行结果 / [ChunkOutcome].
     */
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

            if (!connectionPool.acquire(control, ::isDetached, abortFlag)) {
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

                conn = openHttpConnectionWithRedirects(
                    urlString = record.url,
                    method = "GET",
                    headers = record.headers,
                    extraHeaders = extraHeaders,
                    postBody = null,
                    control = control
                )
                if (control.isStopped() || abortFlag.get()) {
                    return ChunkOutcome(completed = false, recoverable = true)
                }

                val status = conn.responseCode
                if (status == HttpURLConnection.HTTP_OK) {
                    // 服务端返回 200 而非 206，说明远端文件发生变更或不再支持 Range
                    return ChunkOutcome(completed = false, remoteChanged = true)
                }
                if (status == 416) {
                    if (mp.validateRangeConsistency) {
                        return ChunkOutcome(completed = false, remoteChanged = true)
                    }
                    return ChunkOutcome(
                        completed = false,
                        recoverable = false,
                        errorCode = "http_error",
                        errorMessage = "Chunk ${chunk.index} HTTP 416 Range Not Satisfiable",
                        httpStatus = 416
                    )
                }
                if (status != HttpURLConnection.HTTP_PARTIAL) {
                    retryRecoverable = status == 408 || status == 429 || status in 500..599
                    retryErrorCode = "http_error"
                    retryErrorMessage = "Chunk ${chunk.index} HTTP $status ${conn.responseMessage ?: ""}".trim()
                    retryHttpStatus = status
                    shouldRetry = retryRecoverable
                } else {
                    val contentRange = conn.getHeaderField("Content-Range")
                    val parsedRange = parseContentRange(contentRange)
                    if (parsedRange == null ||
                        parsedRange.first != rangeStart ||
                        (parsedRange.third > 0L && expectedTotalBytes > 0L && parsedRange.third != expectedTotalBytes)
                    ) {
                        if (mp.validateRangeConsistency) {
                            return ChunkOutcome(completed = false, remoteChanged = true)
                        }
                        return ChunkOutcome(
                            completed = false,
                            recoverable = false,
                            errorCode = "range_not_supported",
                            errorMessage = "Chunk ${chunk.index} Content-Range mismatch: $contentRange (expected start=$rangeStart, total=$expectedTotalBytes)",
                            httpStatus = status
                        )
                    }
                    if (mp.validateRangeConsistency) {
                        val respETag = conn.getHeaderField("ETag")?.takeIf { it.isNotEmpty() }
                        val respLastMod = conn.getHeaderField("Last-Modified")?.takeIf { it.isNotEmpty() }
                        if ((expectedETag != null && respETag != null && respETag != expectedETag) ||
                            (expectedETag == null && expectedLastModified != null && respLastMod != null && respLastMod != expectedLastModified)
                        ) {
                            return ChunkOutcome(completed = false, remoteChanged = true)
                        }
                    }

                    val bufSize = bufferSizeBytes.coerceIn(8192, 1048576)
                    val buffer = ByteArray(bufSize)
                    BufferedInputStream(conn.inputStream, bufSize).use { input ->
                        while (!control.isStopped() && !abortFlag.get()) {
                            val remaining = chunkTotal - chunk.downloadedBytes
                            if (remaining <= 0L) break
                            val maxRead = min(buffer.size.toLong(), remaining).toInt()
                            val read = input.read(buffer, 0, maxRead)
                            if (read == -1) break
                            if (read > 0) {
                                val writeOffset = chunk.startByte + chunk.downloadedBytes
                                writeFullyAtPosition(channel, buffer, read, writeOffset)
                                chunk.downloadedBytes += read
                                onBytesWritten(read.toLong())
                                globalBandwidthLimiter.consume(read.toLong(), control, abortFlag)
                                taskLimiter?.consume(read.toLong(), control, abortFlag)
                            }
                        }
                    }

                    if (control.isStopped() || abortFlag.get()) {
                        return ChunkOutcome(completed = false, recoverable = true)
                    }
                    if (chunk.downloadedBytes >= chunkTotal) {
                        return ChunkOutcome(completed = true)
                    }
                    // 流提前 EOF 且未写满本分片，必须触发重试续传
                    shouldRetry = true
                    retryErrorCode = "network_error"
                    retryErrorMessage = "Chunk ${chunk.index} premature EOF (${chunk.downloadedBytes}/$chunkTotal)"
                    retryRecoverable = true
                }
            } catch (e: Exception) {
                if (control.isStopped() || abortFlag.get()) {
                    return ChunkOutcome(completed = false, recoverable = true)
                }
                shouldRetry = true
                retryErrorCode = "network_error"
                retryErrorMessage = e.message ?: e.javaClass.simpleName
                retryRecoverable = true
            } finally {
                if (conn != null) {
                    control.unregisterConnection(conn)
                    runCatching { conn.disconnect() }
                }
                connectionPool.release()
            }

            if (shouldRetry && chunkAttempt < mp.chunkMaxRetries) {
                chunkAttempt++
                chunk.retryCount = chunkAttempt
                val delayMs = min(
                    mp.retryMaxDelayMs,
                    mp.retryBaseDelayMs * (1L shl min(chunkAttempt - 1, 10))
                )
                sleepInterruptibly(delayMs, control, abortFlag)
            } else {
                return ChunkOutcome(
                    completed = false,
                    recoverable = retryRecoverable,
                    errorCode = retryErrorCode,
                    errorMessage = retryErrorMessage,
                    httpStatus = retryHttpStatus
                )
            }
        }
        return ChunkOutcome(completed = false, recoverable = true)
    }

    /**
     * 使用 [FileChannel] 将字节数组完整写入到文件的绝对偏移位置（线程安全，不修改通道游标）。
     *
     * Writes all [length] bytes of [data] to [channel] at absolute file offset [position].
     *
     * @param channel 目标文件通道 / Destination [FileChannel].
     * @param data 源字节数组 / Source byte buffer.
     * @param length 要写入的字节长度 / Number of bytes to write.
     * @param position 文件中的绝对起始偏移 / Absolute byte offset in the file.
     */
    private fun writeFullyAtPosition(
        channel: FileChannel,
        data: ByteArray,
        length: Int,
        position: Long
    ) {
        val bb = ByteBuffer.wrap(data, 0, length)
        var offset = position
        while (bb.hasRemaining()) {
            val written = channel.write(bb, offset)
            offset += written
        }
    }

    /**
     * 执行单流下载尝试（支持断点续传或直接复用探测阶段返回的 `200 OK` 连接）。
     *
     * Performs a single-stream download attempt, supporting HTTP `Range` resumption or
     * direct reuse of a `200 OK` probe connection.
     *
     * @param record 目标任务记录 / Target [TaskRecord].
     * @param control 任务生命周期控制句柄 / Lifecycle [WorkerControl].
     * @param existingConnection 可选已打开的 `200 OK` 连接 / Optional already-open `200 OK` connection to reuse.
     * @param alreadyHoldsPermit 调用方是否已持有连接池许可 / Whether the caller already holds a connection pool permit.
     * @return 本次单流尝试结果 / [AttemptOutcome].
     */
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
                if (!connectionPool.acquire(control, ::isDetached)) {
                    return AttemptOutcome(completed = false, recoverable = true)
                }
                holdsPermit = true
            }

            if (getSidecarMetaFile(record.savePath).exists()) {
                runCatching { partFile.delete() }
                deleteSidecarFiles(record.savePath)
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
                    record.eTag?.let { extraHeaders["If-Range"] = it }
                }
                connection = openHttpConnectionWithRedirects(
                    urlString = record.url,
                    method = record.method,
                    headers = record.headers,
                    extraHeaders = extraHeaders,
                    postBody = record.postBody,
                    control = control
                )
            }

            if (control.isStopped()) {
                return AttemptOutcome(completed = false, recoverable = true)
            }

            val status = connection.responseCode
            if (status == 416) {
                runCatching { partFile.delete() }
                deleteSidecarFiles(record.savePath)
                synchronized(record) {
                    record.downloadedBytes = 0L
                    record.eTag = null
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

            if (checkDiskSpace && totalBytes > 0L) {
                val existingLen = if (isPartial && partFile.exists()) partFile.length() else 0L
                val required = max(0L, totalBytes - existingLen)
                if (!hasEnoughDiskSpace(File(record.saveDirectory), required)) {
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
            val bufSize = bufferSizeBytes.coerceIn(8192, 1048576)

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
                    var currentBytes = startBytes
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
                        if (elapsed >= progressUpdateIntervalMs) {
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
                            emitTaskUpdate(record)
                            updateTaskNotification(record)
                            lastEmitTime = now
                            lastEmitBytes = currentBytes
                        }
                    }
                }
            }

            if (control.isStopped()) {
                return AttemptOutcome(completed = false, recoverable = true)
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
                deleteSidecarFiles(record.savePath)
            }
        }
    }

    /**
     * 对已下载完成的 `.part` 文件执行预期大小检查、哈希校验、原子重命名并清理 `.part.meta`。
     *
     * Verifies optional expected file size and checksum, atomically moves `.part` to final destination,
     * cleans up sidecar metadata, and marks the task completed.
     *
     * @param record 目标任务记录 / Target [TaskRecord].
     * @param partFile 已下载完成的 `.part` 文件 / Completed `.part` file.
     * @param expectedTotal 已知总字节数（未知为 `-1`） / Known total size in bytes, or `-1`.
     * @return 完成或校验失败的结果 / [AttemptOutcome].
     */
    private fun finalizeCompletedPartFile(
        record: TaskRecord,
        partFile: File,
        expectedTotal: Long
    ): AttemptOutcome {
        val reqExpectedSize = record.expectedFileSize
        if (reqExpectedSize != null && reqExpectedSize > 0L && partFile.length() != reqExpectedSize) {
            runCatching { partFile.delete() }
            deleteSidecarFiles(record.savePath)
            return AttemptOutcome(
                completed = false,
                recoverable = false,
                errorCode = "size_mismatch",
                errorMessage = "File size mismatch: expected $reqExpectedSize, got ${partFile.length()}"
            )
        }

        val computedHash = if (!record.expectedChecksum.isNullOrEmpty()) {
            computeFileHash(partFile, record.checksumAlgorithm)
        } else {
            null
        }

        if (!record.expectedChecksum.isNullOrEmpty() &&
            !computedHash.equals(record.expectedChecksum, ignoreCase = true)
        ) {
            runCatching { partFile.delete() }
            deleteSidecarFiles(record.savePath)
            return AttemptOutcome(
                completed = false,
                recoverable = false,
                errorCode = "checksum_mismatch",
                errorMessage = "Checksum mismatch: expected ${record.expectedChecksum}, got $computedHash"
            )
        }

        val destFile = File(record.savePath)
        if (destFile.exists()) {
            destFile.delete()
        }
        if (!partFile.renameTo(destFile)) {
            partFile.copyTo(destFile, overwrite = true)
            partFile.delete()
        }
        deleteSidecarFiles(record.savePath)

        val finalSize = destFile.length()
        val now = System.currentTimeMillis()
        synchronized(record) {
            record.downloadedBytes = finalSize
            if (record.totalBytes <= 0L) {
                record.totalBytes = if (expectedTotal > 0L) expectedTotal else finalSize
            }
            record.progress = 1.0
            record.bytesPerSecond = 0.0
            record.estimatedRemainingMs = 0L
            record.activeChunkCount = 0
            for (c in record.chunks) {
                c.downloadedBytes = c.totalBytes
                c.status = "completed"
            }
            record.computedChecksum = computedHash
            record.status = "completed"
            record.error = null
            record.updatedAtMs = now
            record.completedAtMs = now
        }
        finishWorker(record)
        return AttemptOutcome(completed = true, recoverable = false)
    }

    /**
     * 打开 HTTP 连接并按 `maxRedirects` 手动跟随重定向，始终携带 `Accept-Encoding: identity`。
     *
     * Opens an [HttpURLConnection] and follows HTTP redirects up to `maxRedirects`,
     * always setting `Accept-Encoding: identity`.
     *
     * @param urlString 初始请求地址 / Initial request URL.
     * @param method HTTP 请求方法 / HTTP method.
     * @param headers 合并后的请求头 / Merged request headers.
     * @param extraHeaders 额外请求头（如 `Range`、`If-Range`） / Extra request headers.
     * @param postBody 可选 POST 请求体 / Optional POST body payload.
     * @param control 任务生命周期控制句柄 / Lifecycle [WorkerControl].
     * @return 已建立连接的 [HttpURLConnection] / Connected [HttpURLConnection].
     */
    private fun openHttpConnectionWithRedirects(
        urlString: String,
        method: String,
        headers: Map<String, String>,
        extraHeaders: Map<String, String>,
        postBody: String?,
        control: WorkerControl
    ): HttpURLConnection {
        var currentUrl = urlString
        var currentMethod = method
        var currentBody = postBody
        var redirects = 0
        while (true) {
            val urlObj = URL(currentUrl)
            val conn = (urlObj.openConnection() as HttpURLConnection).apply {
                requestMethod = currentMethod
                connectTimeout = connectTimeoutMs
                readTimeout = readTimeoutMs
                instanceFollowRedirects = false
                useCaches = false
                setRequestProperty("User-Agent", userAgent)
                for ((k, v) in headers) {
                    setRequestProperty(k, v)
                }
                for ((k, v) in extraHeaders) {
                    setRequestProperty(k, v)
                }
                // 强制在用户自定义请求头之后设置，避免 gzip/br 压缩破坏字节偏移
                setRequestProperty("Accept-Encoding", "identity")
                if (currentMethod.equals("POST", ignoreCase = true) && !currentBody.isNullOrEmpty()) {
                    doOutput = true
                    val bodyBytes = currentBody.toByteArray(Charsets.UTF_8)
                    outputStream.use { it.write(bodyBytes) }
                }
            }
            control.registerConnection(conn)
            conn.connect()
            if (control.isStopped()) {
                return conn
            }
            val code = conn.responseCode
            val isRedirect = code == 301 || code == 302 || code == 303 || code == 307 || code == 308
            if (!isRedirect) {
                return conn
            }
            val location = conn.getHeaderField("Location")
            if (location.isNullOrEmpty() || redirects >= maxRedirects) {
                return conn
            }
            control.unregisterConnection(conn)
            runCatching { conn.disconnect() }
            if (control.isStopped()) {
                return conn
            }
            if (code == 303) {
                currentMethod = "GET"
                currentBody = null
            }
            currentUrl = URI(currentUrl).resolve(location).toString()
            redirects++
        }
    }

    /**
     * 规划分片字节区间列表（零 Off-By-One 错误）。
     *
     * Plans contiguous byte ranges for a multipart download task with zero off-by-one errors.
     *
     * @param totalBytes 文件总字节数 / Total file size in bytes.
     * @param config 生效的分片下载配置 / Effective multipart download configuration.
     * @return 按序号递增的分片记录列表 / Ordered list of planned [ChunkRecord] items.
     */
    internal fun planChunks(totalBytes: Long, config: MultipartConfigRecord): List<ChunkRecord> {
        if (totalBytes <= 0L) return emptyList()
        val chunkCount: Int = if (config.maxChunkSizeBytes > 0L) {
            val effectiveMinChunk = max(1L, config.minChunkSizeBytes)
            val chunkSize = max(effectiveMinChunk, config.maxChunkSizeBytes)
            ((totalBytes + chunkSize - 1L) / chunkSize).coerceIn(1L, 1024L).toInt()
        } else {
            val effectiveMinChunk = if (config.minFileSizeBytes in 1L until config.minChunkSizeBytes) {
                max(1L, config.minFileSizeBytes / config.threadsPerTask)
            } else {
                max(1L, config.minChunkSizeBytes)
            }
            val maxBySize = max(1L, totalBytes / effectiveMinChunk)
            min(config.threadsPerTask.toLong(), maxBySize).coerceIn(1L, 16L).toInt()
        }

        val baseSize = totalBytes / chunkCount
        val remainder = totalBytes % chunkCount
        val result = ArrayList<ChunkRecord>(chunkCount)
        var offset = 0L
        for (i in 0 until chunkCount) {
            val size = baseSize + if (i < remainder) 1L else 0L
            val end = offset + size - 1L
            result.add(
                ChunkRecord(
                    index = i,
                    startByte = offset,
                    endByte = end,
                    downloadedBytes = 0L,
                    status = "pending",
                    retryCount = 0
                )
            )
            offset = end + 1L
        }
        return result
    }

    /**
     * 从 `Content-Range` 响应头解析总文件字节数（如 `bytes 0-0/1048576`）。
     *
     * Parses total file byte size from an HTTP `Content-Range` header.
     *
     * @param contentRange `Content-Range` 响应头值 / `Content-Range` header string.
     * @return 文件总字节数，无法解析或为 `*` 时返回 `-1L` / Total size in bytes, or `-1L` if unknown.
     */
    private fun parseTotalFromContentRange(contentRange: String?): Long {
        if (contentRange.isNullOrBlank()) return -1L
        val slash = contentRange.lastIndexOf('/')
        if (slash < 0 || slash + 1 >= contentRange.length) return -1L
        val totalStr = contentRange.substring(slash + 1).trim()
        if (totalStr == "*") return -1L
        return totalStr.toLongOrNull() ?: -1L
    }

    /**
     * 解析完整 `Content-Range` 响应头（格式 `bytes <start>-<end>/<total>`）。
     *
     * Parses a full `Content-Range` header (`bytes <start>-<end>/<total>`).
     *
     * @param contentRange `Content-Range` 响应头值 / `Content-Range` header value.
     * @return `(start, end, total)` 三元组（`total` 为 `*` 时为 `-1L`），格式非法时返回 `null` / `(start, end, total)` triple, or `null` if invalid.
     */
    private fun parseContentRange(contentRange: String?): Triple<Long, Long, Long>? {
        if (contentRange.isNullOrBlank()) return null
        val trimmed = contentRange.trim()
        if (!trimmed.startsWith("bytes ", ignoreCase = true)) return null
        val rest = trimmed.substring(6).trim()
        val slash = rest.indexOf('/')
        if (slash <= 0 || slash + 1 >= rest.length) return null
        val rangePart = rest.substring(0, slash).trim()
        val totalPart = rest.substring(slash + 1).trim()
        val dash = rangePart.indexOf('-')
        if (dash <= 0 || dash + 1 >= rangePart.length) return null
        val start = rangePart.substring(0, dash).trim().toLongOrNull() ?: return null
        val end = rangePart.substring(dash + 1).trim().toLongOrNull() ?: return null
        if (start < 0L || end < start) return null
        val total = if (totalPart == "*") -1L else (totalPart.toLongOrNull() ?: return null)
        return Triple(start, end, total)
    }

    /**
     * 检查目标目录是否有足够的剩余磁盘空间。
     *
     * Checks whether the destination directory has at least [requiredBytes] of free disk space.
     *
     * @param directory 目标保存目录 / Target directory.
     * @param requiredBytes 所需新增字节数 / Additional bytes required.
     * @return 若磁盘空间充足则返回 `true` / `true` if available space is sufficient.
     */
    private fun hasEnoughDiskSpace(directory: File, requiredBytes: Long): Boolean {
        if (requiredBytes <= 0L) return true
        val dir = if (directory.exists()) directory else (directory.parentFile ?: directory)
        val available = runCatching {
            StatFs(dir.absolutePath).availableBytes
        }.getOrElse {
            dir.usableSpace
        }
        if (available <= 0L) {
            // 在受限测试环境无法获取可用空间时默认放行 / Allow if platform reports unavailable metric
            return true
        }
        return available >= requiredBytes
    }

    /**
     * 响应停止标志的可中断短时间片休眠。
     *
     * Sleeps for [totalDelayMs] in short slices while checking stop/abort signals.
     *
     * @param totalDelayMs 目标休眠总毫秒数 / Total sleep duration in milliseconds.
     * @param control 任务生命周期控制句柄 / Lifecycle [WorkerControl].
     * @param abortFlag 可选分片中止标志 / Optional chunk abort flag.
     */
    private fun sleepInterruptibly(
        totalDelayMs: Long,
        control: WorkerControl,
        abortFlag: AtomicBoolean? = null
    ) {
        var remaining = totalDelayMs
        while (remaining > 0L && !control.isStopped() && abortFlag?.get() != true) {
            val slice = min(50L, remaining)
            try {
                Thread.sleep(slice)
            } catch (_: InterruptedException) {
                return
            }
            remaining -= slice
        }
    }

    /**
     * 完成任务后持久化队列、推送更新事件并刷新系统通知。
     *
     * Persists tasks, emits an event update, and refreshes notifications upon task completion.
     *
     * @param record 已完成的任务记录 / Completed [TaskRecord].
     */
    private fun finishWorker(record: TaskRecord) {
        persistTasks()
        emitTaskUpdate(record)
        updateTaskNotification(record)
    }

    /**
     * 将任务标记为失败状态、保存错误信息并通知 Flutter 与系统通知栏。
     *
     * Marks a task as failed, persists error metadata, and emits notifications.
     *
     * @param record 目标任务记录 / Target [TaskRecord].
     * @param code 机器可读错误码 / Machine-readable error code.
     * @param message 人类可读错误描述 / Human-readable error message.
     * @param httpStatus 可选 HTTP 状态码 / Optional HTTP status code.
     * @param recoverable 是否可恢复 / Whether the error is recoverable.
     */
    private fun failTask(
        record: TaskRecord,
        code: String,
        message: String,
        httpStatus: Int?,
        recoverable: Boolean
    ) {
        synchronized(record) {
            record.status = "failed"
            record.bytesPerSecond = 0.0
            record.estimatedRemainingMs = -1L
            record.activeChunkCount = 0
            record.error = ErrorRecord(
                code = code,
                message = message,
                httpStatusCode = httpStatus,
                isRecoverable = recoverable
            )
            record.updatedAtMs = System.currentTimeMillis()
        }
        persistTasks()
        emitTaskUpdate(record)
        updateTaskNotification(record)
    }

    /**
     * 在主线程通过事件通道向 Flutter 推送任务快照。
     *
     * Emits a [TaskRecord] snapshot to Flutter on the main thread.
     *
     * @param record 目标任务记录 / Target [TaskRecord].
     */
    private fun emitTaskUpdate(record: TaskRecord) {
        val snapshot = synchronized(record) { record.toMap() }
        mainThreadPoster(Runnable {
            eventSink?.success(snapshot)
        })
    }

    // --- 通知与前台服务 / Notifications & Foreground Service ---

    /**
     * 确保 Android 8.0+ 通知渠道已创建。
     *
     * Ensures the Android 8.0+ notification channel is created.
     */
    private fun ensureNotificationChannel() {
        if (sdkIntProvider() >= Build.VERSION_CODES.O) {
            val manager = applicationContext.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager
                ?: return
            val channel = NotificationChannel(
                notificationChannelId,
                notificationChannelName,
                NotificationManager.IMPORTANCE_LOW
            ).apply {
                description = "Background file download progress notifications"
                setShowBadge(false)
            }
            manager.createNotificationChannel(channel)
        }
    }

    /**
     * 根据当前活跃任务数同步前台服务状态。
     *
     * Synchronizes the Android foreground service state based on active task count.
     */
    private fun updateForegroundServiceState() {
        val dispatcher = foregroundServiceDispatcher
            ?: XueHuaDownloadForegroundService.defaultDispatcher(applicationContext)
        val activeCount = activeWorkers.size
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = !isDetached && enableNotifications && activeCount > 0,
            channelId = notificationChannelId,
            channelName = notificationChannelName,
            activeCount = activeCount,
            dispatcher = dispatcher
        )
    }

    /**
     * 更新单个任务的系统进度或完成通知。
     *
     * Posts or updates the per-task Android system notification.
     *
     * @param record 目标任务记录 / Target [TaskRecord].
     */
    private fun updateTaskNotification(record: TaskRecord) {
        if (!enableNotifications || !record.notificationConfig.enabled) return
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            val granted = applicationContext.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) ==
                PackageManager.PERMISSION_GRANTED
            if (!granted) return
        }

        val manager = applicationContext.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager
            ?: return
        val title = record.notificationConfig.title?.takeIf { it.isNotEmpty() } ?: record.fileName
        val pct = if (record.progress >= 0.0) (record.progress * 100.0).roundToInt().coerceIn(0, 100) else 0
        val speedText = formatSpeed(record.bytesPerSecond)

        val body = when (record.status) {
            "running" -> formatTemplate(
                record.notificationConfig.runningBody ?: "Downloading ({progress}%) - {speed}",
                record.fileName,
                pct,
                speedText
            )
            "paused" -> "Paused ($pct%)"
            "completed" -> formatTemplate(
                record.notificationConfig.completedBody ?: "Download complete: {fileName}",
                record.fileName,
                100,
                speedText
            )
            "failed" -> formatTemplate(
                record.notificationConfig.failedBody ?: "Download failed: {fileName}",
                record.fileName,
                pct,
                speedText
            )
            else -> return
        }

        val builder = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            Notification.Builder(applicationContext, notificationChannelId)
        } else {
            @Suppress("DEPRECATION")
            Notification.Builder(applicationContext)
        }

        val icon = when (record.status) {
            "completed" -> android.R.drawable.stat_sys_download_done
            "failed" -> android.R.drawable.stat_notify_error
            else -> android.R.drawable.stat_sys_download
        }

        builder.setContentTitle(title)
            .setContentText(body)
            .setSmallIcon(icon)
            .setOngoing(record.status == "running")
            .setAutoCancel(record.status != "running")

        if (record.status == "running" && record.notificationConfig.showProgress) {
            val indeterminate = record.totalBytes <= 0L
            builder.setProgress(100, pct, indeterminate)
        }

        runCatching {
            manager.notify(notificationIdForTask(record.taskId), builder.build())
        }
    }

    /**
     * 取消并移除指定任务的系统通知。
     *
     * Cancels the system notification associated with [taskId].
     *
     * @param taskId 目标任务 ID / Target task identifier.
     */
    private fun cancelTaskNotification(taskId: String) {
        val manager = applicationContext.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager
            ?: return
        runCatching {
            manager.cancel(notificationIdForTask(taskId))
        }
    }

    /**
     * 为任务 ID 生成稳定的通知整型 ID。
     *
     * Computes a deterministic notification integer ID for [taskId].
     *
     * @param taskId 任务唯一 ID / Task identifier.
     * @return 通知整型 ID / Notification ID.
     */
    private fun notificationIdForTask(taskId: String): Int =
        100000 + (taskId.hashCode() and 0x7FFFFFFF) % 800000

    /**
     * 替换通知模板中的占位符。
     *
     * Formats a notification body template by replacing `{fileName}`, `{progress}`, and `{speed}`.
     *
     * @param template 原始模板字符串 / Template string.
     * @param fileName 文件名 / File name.
     * @param progressPct 进度百分比 / Progress percentage (`0`–`100`).
     * @param speed 格式化后的速率字符串 / Formatted speed string.
     * @return 格式化后的文本 / Formatted text.
     */
    private fun formatTemplate(template: String, fileName: String, progressPct: Int, speed: String): String {
        return template
            .replace("{fileName}", fileName)
            .replace("{progress}", progressPct.toString())
            .replace("{speed}", speed)
    }

    /**
     * 将字节/秒速率格式化为易读文本。
     *
     * Formats bytes per second into a human-readable speed string.
     *
     * @param bytesPerSecond 下载速率（字节/秒） / Speed in bytes per second.
     * @return 格式化后的速率字符串 / Formatted speed string.
     */
    private fun formatSpeed(bytesPerSecond: Double): String {
        if (bytesPerSecond <= 0.0) return "0 B/s"
        val kb = bytesPerSecond / 1024.0
        if (kb < 1024.0) return String.format(Locale.US, "%.1f KB/s", kb)
        val mb = kb / 1024.0
        return String.format(Locale.US, "%.2f MB/s", mb)
    }

    // --- 持久化与 Sidecar 元数据 / Persistence & Sidecar Metadata ---

    /**
     * 返回主任务队列 JSON 持久化文件。
     *
     * Returns the JSON file used for persisting the task queue.
     *
     * @return 持久化文件对象 / Persistence [File].
     */
    private fun getPersistenceFile(): File =
        File(applicationContext.filesDir, "xue_hua_downloader_tasks.json")

    /**
     * 返回指定保存路径对应的 `.part.meta` Sidecar 文件。
     *
     * Returns the sidecar `.part.meta` file for a task's [savePath].
     *
     * @param savePath 目标文件绝对路径 / Target file absolute path.
     * @return Sidecar 元数据文件 / Sidecar [File].
     */
    private fun getSidecarMetaFile(savePath: String): File = File("$savePath.part.meta")

    /**
     * 删除指定任务的 `.part.meta` 与 `.part.meta.tmp` 文件。
     *
     * Deletes `.part.meta` and `.part.meta.tmp` files associated with [savePath].
     *
     * @param savePath 目标文件绝对路径 / Target file absolute path.
     */
    private fun deleteSidecarFiles(savePath: String) {
        runCatching { File("$savePath.part.meta").delete() }
        runCatching { File("$savePath.part.meta.tmp").delete() }
    }

    /**
     * 原子写入分片元数据文件 `.part.meta`。
     *
     * Atomically writes multipart sidecar metadata to `<savePath>.part.meta`.
     *
     * @param savePath 目标文件绝对路径 / Target file absolute path.
     * @param metadata 分片元数据快照 / [SidecarMetadata] to persist.
     */
    private fun writeSidecarMetadata(savePath: String, metadata: SidecarMetadata) {
        runCatching {
            val target = getSidecarMetaFile(savePath)
            target.parentFile?.mkdirs()
            val tmp = File("${target.absolutePath}.tmp")
            tmp.writeText(metadata.toJson().toString(), Charsets.UTF_8)
            if (!tmp.renameTo(target)) {
                if (target.exists()) target.delete()
                if (!tmp.renameTo(target)) {
                    tmp.copyTo(target, overwrite = true)
                    tmp.delete()
                }
            }
        }
    }

    /**
     * 读取并解析 `.part.meta` 分片元数据文件。
     *
     * Reads and parses `<savePath>.part.meta` if present and valid.
     *
     * @param savePath 目标文件绝对路径 / Target file absolute path.
     * @return 解析成功的 [SidecarMetadata]，不存在或损坏时返回 `null` / Parsed [SidecarMetadata], or `null`.
     */
    private fun readSidecarMetadata(savePath: String): SidecarMetadata? {
        val file = getSidecarMetaFile(savePath)
        if (!file.exists()) return null
        return runCatching {
            val obj = JSONObject(file.readText(Charsets.UTF_8))
            SidecarMetadata.fromJson(obj)
        }.getOrNull()
    }

    /**
     * 根据磁盘状态同步任务的 `downloadedBytes` 与 `progress`（严格优先读取 `.part.meta` 以避免预分配进度虚高）。
     *
     * Synchronizes a task's `downloadedBytes` and `progress` from disk, strictly summing chunk bytes
     * from `.part.meta` when present so preallocated `.part` file length never inflates progress.
     *
     * @param record 持有对象锁的任务记录 / [TaskRecord] (caller must hold `synchronized(record)`).
     */
    private fun syncDownloadedBytesFromDiskLocked(record: TaskRecord) {
        val partFile = File("${record.savePath}.part")
        if (!partFile.exists()) {
            record.downloadedBytes = 0L
            record.progress = 0.0
            record.eTag = null
            record.lastModified = null
            record.isMultipart = false
            record.chunkCount = 1
            record.chunks.clear()
            deleteSidecarFiles(record.savePath)
            return
        }
        val metaFile = getSidecarMetaFile(record.savePath)
        if (metaFile.exists()) {
            val sidecar = readSidecarMetadata(record.savePath)
            if (sidecar != null && sidecar.isValidFor(record.url)) {
                val sumBytes = sidecar.chunks.sumOf { it.downloadedBytes }
                record.isMultipart = true
                record.chunkCount = sidecar.chunks.size
                record.totalBytes = sidecar.totalBytes
                record.downloadedBytes = sumBytes
                record.chunks.clear()
                record.chunks.addAll(sidecar.chunks.map {
                    if (it.status == "running") it.copy(status = "paused") else it.copy()
                })
                if (sidecar.totalBytes > 0L) {
                    record.progress = (sumBytes.toDouble() / sidecar.totalBytes.toDouble()).coerceIn(0.0, 1.0)
                }
                return
            }
            // Sidecar 损坏或 URL 失配：严禁回退读取预分配 .part 物理大小，直接清理
            runCatching { partFile.delete() }
            deleteSidecarFiles(record.savePath)
            record.downloadedBytes = 0L
            record.progress = 0.0
            record.eTag = null
            record.lastModified = null
            record.isMultipart = false
            record.chunkCount = 1
            record.chunks.clear()
            return
        }
        record.downloadedBytes = partFile.length()
        if (record.totalBytes > 0L) {
            record.progress = (record.downloadedBytes.toDouble() / record.totalBytes.toDouble()).coerceIn(0.0, 1.0)
        }
    }

    /**
     * 原子持久化全量任务列表到 `xue_hua_downloader_tasks.json`。
     *
     * Atomically persists all tasks to `xue_hua_downloader_tasks.json`.
     */
    private fun persistTasks() {
        synchronized(persistenceLock) {
            runCatching {
                val arr = JSONArray()
                for (record in tasks.values) {
                    val json = synchronized(record) { record.toJson() }
                    arr.put(json)
                }
                val targetFile = getPersistenceFile()
                targetFile.parentFile?.mkdirs()
                val tmpFile = File(targetFile.parentFile, "${targetFile.name}.tmp")
                tmpFile.writeText(arr.toString(), Charsets.UTF_8)
                if (!tmpFile.renameTo(targetFile)) {
                    if (targetFile.exists()) {
                        targetFile.delete()
                    }
                    if (!tmpFile.renameTo(targetFile)) {
                        tmpFile.copyTo(targetFile, overwrite = true)
                        tmpFile.delete()
                    }
                }
            }
        }
    }

    /**
     * 启动时从磁盘加载持久化任务，并将中断的分片 `running` 状态安全恢复为 `paused`。
     *
     * Loads persisted tasks on startup, safely restoring interrupted running tasks and chunks to `paused`.
     */
    private fun loadPersistedTasks() {
        synchronized(persistenceLock) {
            val file = getPersistenceFile()
            if (!file.exists()) return
            runCatching {
                val text = file.readText(Charsets.UTF_8)
                val arr = JSONArray(text)
                for (i in 0 until arr.length()) {
                    val obj = arr.optJSONObject(i) ?: continue
                    val record = TaskRecord.fromJson(obj)
                    if (record.status == "running" || record.status == "queued") {
                        record.status = if (autoResumeOnStartup) "queued" else "paused"
                        record.bytesPerSecond = 0.0
                        record.estimatedRemainingMs = -1L
                        record.activeChunkCount = 0
                    }
                    if (record.status != "completed") {
                        syncDownloadedBytesFromDiskLocked(record)
                    }
                    tasks[record.taskId] = record
                }
            }
        }
    }

    // --- 通用工具方法 / Utilities ---

    /**
     * 获取 Android 默认下载保存目录。
     *
     * Resolves the default Android download directory.
     *
     * @return 默认下载目录对象 / Default download directory [File].
     */
    private fun getDefaultDownloadDirectory(): File {
        val extDir = applicationContext.getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS)
        val dir = extDir ?: File(applicationContext.filesDir, "downloads")
        if (!dir.exists()) {
            dir.mkdirs()
        }
        return dir
    }

    /**
     * 清理文件名中的非法路径字符。
     *
     * Sanitizes a file name by replacing OS-reserved path characters.
     *
     * @param name 原始文件名 / Raw file name.
     * @return 安全的文件名 / Sanitized file name.
     */
    private fun sanitizeFileName(name: String): String {
        val cleaned = name.replace(Regex("[\\\\/:*?\"<>|]"), "_").trim()
        return cleaned.ifEmpty { "download_${System.currentTimeMillis()}.bin" }
    }

    /**
     * 从远程 URL 路径推断目标文件名。
     *
     * Infers a destination file name from the URL path.
     *
     * @param url 远程 URL 字符串 / Source URL string.
     * @return 推断得到的安全文件名 / Inferred sanitized file name.
     */
    private fun inferFileNameFromUrl(url: String): String {
        return try {
            val path = URL(url).path
            val rawLast = path.substringAfterLast('/', "")
            val decoded = URLDecoder.decode(rawLast, "UTF-8")
            sanitizeFileName(decoded.ifEmpty { "download_${System.currentTimeMillis()}.bin" })
        } catch (_: Exception) {
            "download_${System.currentTimeMillis()}.bin"
        }
    }

    /**
     * 按冲突策略解析目标文件（`uniqueName` 会同时避开已存在的 `.part` 与 `.part.meta`）。
     *
     * Resolves the destination file path according to [conflictResolution], avoiding existing
     * `.part` and `.part.meta` files when using `uniqueName`.
     *
     * @param dir 保存目录 / Target directory.
     * @param fileName 期望文件名 / Desired file name.
     * @param conflictResolution 冲突策略 / Conflict resolution policy.
     * @return 解析后的目标文件 / Resolved destination [File].
     */
    private fun resolveDestinationFile(dir: File, fileName: String, conflictResolution: String): File {
        val initial = File(dir, fileName)
        if (conflictResolution != "uniqueName" || !initial.exists()) {
            return initial
        }
        val dotIndex = fileName.lastIndexOf('.')
        val base = if (dotIndex > 0) fileName.substring(0, dotIndex) else fileName
        val ext = if (dotIndex > 0) fileName.substring(dotIndex) else ""
        var counter = 1
        while (true) {
            val candidate = File(dir, "$base ($counter)$ext")
            if (!candidate.exists() &&
                !File("${candidate.absolutePath}.part").exists() &&
                !File("${candidate.absolutePath}.part.meta").exists()
            ) {
                return candidate
            }
            counter++
        }
    }

    /**
     * 流式计算文件 MD5 或 SHA-256 十六进制哈希值。
     *
     * Computes a streaming MD5 or SHA-256 hexadecimal hash of [file].
     *
     * @param file 待校验文件 / File to hash.
     * @param algorithm 哈希算法（`md5` 或 `sha256`） / Hash algorithm (`md5` or `sha256`).
     * @return 小写十六进制哈希字符串 / Lowercase hexadecimal digest string.
     */
    private fun computeFileHash(file: File, algorithm: String): String {
        val digestName = if (algorithm.equals("md5", ignoreCase = true)) "MD5" else "SHA-256"
        val digest = MessageDigest.getInstance(digestName)
        FileInputStream(file).use { fis ->
            val buf = ByteArray(16 * 1024)
            var r: Int
            while (fis.read(buf).also { r = it } != -1) {
                digest.update(buf, 0, r)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it) }
    }

    /**
     * 检查当前激活网络是否为非计费网络（Wi-Fi / 以太网）。
     *
     * Checks whether the currently active network is unmetered (Wi-Fi / Ethernet).
     *
     * @return 非计费网络可用时返回 `true` / `true` if an unmetered network is active.
     */
    private fun isUnmeteredNetworkAvailable(): Boolean {
        val cm = applicationContext.getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager
            ?: return true
        val net = cm.activeNetwork ?: return false
        val caps = cm.getNetworkCapabilities(net) ?: return false
        return caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED) ||
            caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) ||
            caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)
    }

    /**
     * 将优先级字符串映射为数值等级。
     *
     * Maps a priority string to its numeric scheduling rank.
     *
     * @param priority 优先级字符串 / Priority wire string.
     * @return 数值优先级等级 / Numeric priority level.
     */
    private fun priorityLevel(priority: String): Int = when (priority) {
        "critical" -> 3
        "high" -> 2
        "normal" -> 1
        else -> 0
    }

    // --- 内部控制与数据模型 / Internal Control & Data Models ---

    /**
     * 探测决策动作枚举。
     *
     * Action decided after probing remote server range support.
     */
    private enum class ProbeAction {
        /** 启用多线程分片下载 / Start parallel multipart download. */
        USE_MULTIPART,

        /** 直接复用 200 OK 连接流进行单流下载 / Reuse open 200 OK stream for single-stream download. */
        REUSE_SINGLE_STREAM,

        /** 降级为常规单流下载 / Fall back to standard single-stream download. */
        FALLBACK_SINGLE_STREAM,

        /** 探测失败并终止本次尝试 / Fail this download attempt. */
        FAIL
    }

    /**
     * 服务端探测结果模型。
     *
     * Result returned by multipart server probing.
     *
     * @property action 探测决定的后续下载动作 / Probe decision determining next execution path.
     * @property totalBytes 探测到的文件总字节数，未知为 `-1` / Detected total file size in bytes, or `-1` if unknown.
     * @property eTag 服务端返回的 `ETag` 校验标识 / Server `ETag` validator, if present.
     * @property lastModified 服务端返回的 `Last-Modified` 校验标识 / Server `Last-Modified` validator, if present.
     * @property mimeType 服务端返回的 MIME 类型 / Server `Content-Type` MIME type.
     * @property reusableConnection 当 `rangeGet` 返回 `200 OK` 时可直接复用的连接 / Reusable HTTP connection when `rangeGet` receives `200 OK`.
     * @property holdsConnectionPermit 复用连接当前是否持有全局连接许可 / Whether [reusableConnection] currently holds a connection pool permit.
     * @property recoverable 探测失败时错误是否可重试恢复 / Whether a probe failure is recoverable.
     * @property errorCode 探测失败时的错误码 / Machine-readable error code on probe failure.
     * @property errorMessage 探测失败时的错误描述 / Diagnostic error message on probe failure.
     * @property httpStatus 探测返回的 HTTP 状态码 / HTTP status code returned by the probe.
     */
    private data class ProbeResult(
        val action: ProbeAction,
        val totalBytes: Long = -1L,
        val eTag: String? = null,
        val lastModified: String? = null,
        val mimeType: String? = null,
        val reusableConnection: HttpURLConnection? = null,
        val holdsConnectionPermit: Boolean = false,
        val recoverable: Boolean = true,
        val errorCode: String? = null,
        val errorMessage: String? = null,
        val httpStatus: Int? = null
    )

    /**
     * 单分片执行结果模型。
     *
     * Execution outcome of a single chunk download worker.
     *
     * @property completed 该分片是否完整下载 / Whether the chunk completed successfully.
     * @property remoteChanged 是否检测到远端文件已变更（如 `ETag`/`Last-Modified` 不一致或 412/200） / Whether remote resource change was detected.
     * @property recoverable 失败时是否可重试 / Whether failure is recoverable.
     * @property errorCode 失败时的错误码 / Machine-readable error code.
     * @property errorMessage 失败时的错误描述 / Diagnostic error message.
     * @property httpStatus 失败时的 HTTP 状态码 / HTTP status code if available.
     */
    private data class ChunkOutcome(
        val completed: Boolean,
        val remoteChanged: Boolean = false,
        val recoverable: Boolean = true,
        val errorCode: String? = null,
        val errorMessage: String? = null,
        val httpStatus: Int? = null
    ) {
        /**
         * 将分片失败结果转换为任务级 [AttemptOutcome]。
         *
         * Converts this chunk outcome into a task-level [AttemptOutcome].
         *
         * @return 任务级尝试结果 / Task-level [AttemptOutcome].
         */
        fun toAttemptOutcome(): AttemptOutcome = AttemptOutcome(
            completed = completed,
            recoverable = recoverable,
            errorCode = errorCode,
            errorMessage = errorMessage,
            httpStatus = httpStatus
        )
    }

    /**
     * 可中断的全局 HTTP 连接许可池。
     *
     * Interruptible global HTTP connection permit pool enforcing `maxTotalConnections`.
     */
    private class ConnectionPermitPool(initialMax: Int) {
        private val lock = ReentrantLock()
        private val available = lock.newCondition()
        private var maxPermits: Int = initialMax.coerceIn(1, 64)
        private var inUse: Int = 0

        /**
         * 动态更新连接池最大许可上限。
         *
         * Dynamically updates the maximum number of concurrent HTTP permits.
         *
         * @param newMax 新的连接上限（`1`–`64`） / New permit limit (`1`–`64`).
         */
        fun updateMaxPermits(newMax: Int) {
            lock.withLock {
                maxPermits = newMax.coerceIn(1, 64)
                available.signalAll()
            }
        }

        /**
         * 申请 1 个 HTTP 连接许可，等待期间每 50ms 响应停止与卸载标志。
         *
         * Acquires one HTTP connection permit while polling stop/abort/detach flags every 50ms.
         *
         * @param control 任务控制句柄 / Task [WorkerControl].
         * @param detachedProvider 插件卸载状态检查器 / Detached state provider.
         * @param abortFlag 可选分片中止标志 / Optional chunk abort flag.
         * @return 成功获取许可返回 `true`，被中断返回 `false` / `true` if acquired, `false` if interrupted.
         */
        fun acquire(
            control: WorkerControl,
            detachedProvider: () -> Boolean,
            abortFlag: AtomicBoolean? = null
        ): Boolean {
            lock.withLock {
                while (inUse >= maxPermits) {
                    if (control.isStopped() || detachedProvider() || abortFlag?.get() == true) {
                        return false
                    }
                    try {
                        available.await(50L, TimeUnit.MILLISECONDS)
                    } catch (_: InterruptedException) {
                        return false
                    }
                }
                if (control.isStopped() || detachedProvider() || abortFlag?.get() == true) {
                    return false
                }
                inUse++
                return true
            }
        }

        /**
         * 归还 1 个 HTTP 连接许可并唤醒等待线程。
         *
         * Releases one HTTP connection permit and notifies waiting threads.
         */
        fun release() {
            lock.withLock {
                if (inUse > 0) {
                    inUse--
                }
                available.signalAll()
            }
        }
    }

    /**
     * 线程安全的令牌桶带宽限速器。
     *
     * Thread-safe token-bucket bandwidth limiter for global and per-task rate limiting.
     */
    private class BandwidthLimiter(initialBytesPerSec: Long) {
        private val lock = Any()
        @Volatile
        private var bytesPerSec: Long = initialBytesPerSec.coerceAtLeast(0L)
        private var availableTokens: Double = initialBytesPerSec.toDouble()
        private var lastRefillNs: Long = System.nanoTime()

        /**
         * 更新限速阈值（字节/秒，`0` 表示不限速）。
         *
         * Updates the rate limit in bytes per second (`0` disables throttling).
         *
         * @param newRate 新的限速值（字节/秒） / New limit in bytes per second.
         */
        fun updateRate(newRate: Long) {
            synchronized(lock) {
                bytesPerSec = newRate.coerceAtLeast(0L)
                availableTokens = bytesPerSec.toDouble()
                lastRefillNs = System.nanoTime()
            }
        }

        /**
         * 消费指定字节数的令牌；不足时按短时间片休眠并响应停止标志。
         *
         * Consumes tokens for [bytes], sleeping in short interruptible slices when throttled.
         *
         * @param bytes 已读取字节数 / Number of bytes transferred.
         * @param control 任务控制句柄 / Task [WorkerControl].
         * @param abortFlag 可选分片中止标志 / Optional chunk abort flag.
         */
        fun consume(bytes: Long, control: WorkerControl, abortFlag: AtomicBoolean? = null) {
            val rate = bytesPerSec
            if (rate <= 0L || bytes <= 0L) return
            var sleepMs = 0L
            synchronized(lock) {
                val now = System.nanoTime()
                val elapsedSec = (now - lastRefillNs) / 1_000_000_000.0
                if (elapsedSec > 0.0) {
                    availableTokens = min(rate.toDouble(), availableTokens + elapsedSec * rate)
                    lastRefillNs = now
                }
                availableTokens -= bytes.toDouble()
                if (availableTokens < 0.0) {
                    sleepMs = ((-availableTokens / rate) * 1000.0).toLong().coerceAtLeast(1L)
                }
            }
            var remaining = sleepMs
            while (remaining > 0L && !control.isStopped() && abortFlag?.get() != true) {
                val slice = min(50L, remaining)
                try {
                    Thread.sleep(slice)
                } catch (_: InterruptedException) {
                    return
                }
                remaining -= slice
            }
        }
    }

    /**
     * 管理单任务所有在途连接、主/分片 Future 与退出栅栏的控制句柄。
     *
     * Coordinates cancellation, active connections, chunk futures, and clean exit awaiting for a task.
     */
    private class WorkerControl(
        private val onPause: (() -> Unit)? = null
    ) {
        private val stopped = AtomicBoolean(false)
        private val deletePartialOnExit = AtomicBoolean(false)
        private val exitLatch = CountDownLatch(1)
        @Volatile
        var future: Future<*>? = null
        private val connections = CopyOnWriteArrayList<HttpURLConnection>()
        private val subFutures = CopyOnWriteArrayList<Future<*>>()

        /**
         * 注册一个在途 HTTP 连接以便暂停或取消时立即断开。
         *
         * Registers an active [HttpURLConnection] for immediate disconnection on stop.
         *
         * @param conn 在途连接 / Active [HttpURLConnection].
         */
        fun registerConnection(conn: HttpURLConnection) {
            connections.add(conn)
            if (stopped.get()) {
                runCatching { conn.disconnect() }
            }
        }

        /**
         * 注销已结束的 HTTP 连接。
         *
         * Unregisters a finished [HttpURLConnection].
         *
         * @param conn 已结束连接 / Finished [HttpURLConnection].
         */
        fun unregisterConnection(conn: HttpURLConnection) {
            connections.remove(conn)
        }

        /**
         * 注册分片工作线程 Future。
         *
         * Registers a chunk worker [Future].
         *
         * @param f 分片 Future / Chunk worker [Future].
         */
        fun registerSubFuture(f: Future<*>) {
            subFutures.add(f)
            if (stopped.get()) {
                f.cancel(true)
            }
        }

        /**
         * 注销已完成的分片工作线程 Future。
         *
         * Unregisters a completed chunk worker [Future].
         *
         * @param f 分片 Future / Completed chunk worker [Future].
         */
        fun unregisterSubFuture(f: Future<*>) {
            subFutures.remove(f)
        }

        /**
         * 断开当前所有在途 HTTP 连接（不设置任务级停止标志，用于分片失败/ETag 变更中止）。
         *
         * Disconnects all active HTTP connections without marking the parent task stopped.
         */
        fun disconnectActiveConnections() {
            for (conn in connections) {
                runCatching { conn.disconnect() }
            }
        }

        /**
         * 触发任务暂停：设置停止标志、断开所有连接并中断主线程与分片线程。
         *
         * Triggers pause by setting stopped state, disconnecting all connections, and interrupting workers.
         */
        fun pause() {
            stopped.set(true)
            onPause?.invoke()
            disconnectActiveConnections()
            for (f in subFutures) {
                f.cancel(true)
            }
            future?.cancel(true)
        }

        /**
         * 触发任务取消：设置停止标志、断开所有连接并中断主线程与分片线程。
         *
         * Triggers cancel by setting stopped state, disconnecting all connections, and interrupting workers.
         *
         * @param deletePartial 工作线程退出关闭文件通道后是否补删 `.part` 与 `.part.meta` / Whether to delete partial files after worker exit.
         */
        fun cancel(deletePartial: Boolean = false) {
            if (deletePartial) {
                deletePartialOnExit.set(true)
            }
            stopped.set(true)
            disconnectActiveConnections()
            for (f in subFutures) {
                f.cancel(true)
            }
            future?.cancel(true)
        }

        /**
         * 返回工作线程退出时是否需要补删 `.part` 与 `.part.meta` 文件。
         *
         * Returns whether partial and sidecar files should be deleted once the worker exits.
         *
         * @return 需要清理临时文件时返回 `true` / `true` if partial files should be cleaned on exit.
         */
        fun shouldDeletePartialOnExit(): Boolean = deletePartialOnExit.get()

        /**
         * 标记任务主工作线程及其所有分片线程已完全退出。
         *
         * Signals that the task worker and all child chunk workers have exited.
         */
        fun markExited() {
            exitLatch.countDown()
        }

        /**
         * 返回工作线程是否已完全退出。
         *
         * Returns whether the worker thread and all child chunk workers have exited.
         *
         * @return 已退出返回 `true` / `true` if the worker has exited.
         */
        fun isExited(): Boolean = exitLatch.count == 0L

        /**
         * 阻塞等待任务工作线程退出，最长等待 [timeoutMs] 毫秒。
         *
         * Awaits worker exit up to [timeoutMs] milliseconds.
         *
         * @param timeoutMs 最大等待毫秒数 / Maximum wait duration in milliseconds.
         * @return 在超时前退出返回 `true`，超时或被中断返回 `false` / `true` if exited before timeout, `false` otherwise.
         */
        fun awaitExit(timeoutMs: Long): Boolean {
            return try {
                exitLatch.await(timeoutMs, TimeUnit.MILLISECONDS)
            } catch (_: InterruptedException) {
                Thread.currentThread().interrupt()
                false
            }
        }

        /**
         * 返回当前是否已收到暂停或取消信号。
         *
         * Returns whether pause or cancel has been requested.
         *
         * @return 停止状态标志 / Stopped flag.
         */
        fun isStopped(): Boolean = stopped.get()
    }

    /**
     * 单次任务下载尝试结果。
     *
     * Outcome of a single task-level download attempt.
     *
     * @property completed 本次尝试是否成功完成下载 / Whether the attempt finished downloading.
     * @property recoverable 失败时是否允许继续重试 / Whether the failure is recoverable via retry.
     * @property errorCode 失败错误码 / Machine-readable error code.
     * @property errorMessage 失败诊断信息 / Diagnostic error message.
     * @property httpStatus 远端返回的 HTTP 状态码 / Optional HTTP status code.
     */
    private data class AttemptOutcome(
        val completed: Boolean,
        val recoverable: Boolean,
        val errorCode: String? = null,
        val errorMessage: String? = null,
        val httpStatus: Int? = null
    )

    /**
     * 原生分片下载配置记录（含边界钳位）。
     *
     * Native multipart download configuration record with boundary clamping.
     *
     * @property enabled 是否启用分片下载 / Whether multipart download is enabled.
     * @property threadsPerTask 单任务并发分片线程数（1..16） / Concurrent chunk threads per task (1..16).
     * @property minFileSizeBytes 启用分片的最小文件字节数 / Minimum file size in bytes to trigger multipart.
     * @property minChunkSizeBytes 单分片最小字节数 / Minimum size per chunk in bytes.
     * @property maxChunkSizeBytes 单分片最大字节数（0 表示均分） / Maximum size per chunk in bytes (`0` for even split).
     * @property probeStrategy Range 探测策略字符串 / Server range probe strategy wire value.
     * @property chunkMaxRetries 单分片最大重试次数 / Maximum retries per chunk.
     * @property retryBaseDelayMs 分片退避重试基准延迟（毫秒） / Base backoff delay in milliseconds.
     * @property retryMaxDelayMs 分片退避重试最大延迟（毫秒） / Maximum backoff delay in milliseconds.
     * @property fallbackToSingleStream 不支持分片时是否降级单流 / Whether to fall back to single-stream download.
     * @property validateRangeConsistency 是否校验 `If-Range`/`ETag` 一致性 / Whether to validate range consistency.
     * @property preallocateFile 是否预分配 `.part` 文件 / Whether to preallocate `.part` file.
     */
    internal data class MultipartConfigRecord(
        val enabled: Boolean = true,
        val threadsPerTask: Int = 3,
        val minFileSizeBytes: Long = 2L * 1024L * 1024L,
        val minChunkSizeBytes: Long = 512L * 1024L,
        val maxChunkSizeBytes: Long = 0L,
        val probeStrategy: String = "rangeGet",
        val chunkMaxRetries: Int = 3,
        val retryBaseDelayMs: Long = 500L,
        val retryMaxDelayMs: Long = 5000L,
        val fallbackToSingleStream: Boolean = true,
        val validateRangeConsistency: Boolean = true,
        val preallocateFile: Boolean = true
    ) {
        /**
         * 序列化为 JSON 对象。
         *
         * Serializes this configuration to a [JSONObject].
         *
         * @return JSON 对象 / Serialized [JSONObject].
         */
        fun toJson(): JSONObject = JSONObject().apply {
            put("enabled", enabled)
            put("threadsPerTask", threadsPerTask)
            put("minFileSizeBytes", minFileSizeBytes)
            put("minChunkSizeBytes", minChunkSizeBytes)
            put("maxChunkSizeBytes", maxChunkSizeBytes)
            put("probeStrategy", probeStrategy)
            put("chunkMaxRetries", chunkMaxRetries)
            put("retryBaseDelayMs", retryBaseDelayMs)
            put("retryMaxDelayMs", retryMaxDelayMs)
            put("fallbackToSingleStream", fallbackToSingleStream)
            put("validateRangeConsistency", validateRangeConsistency)
            put("preallocateFile", preallocateFile)
        }

        companion object {
            /**
             * 从平台通道映射解析并钳位 [MultipartConfigRecord]。
             *
             * Parses and clamps a [MultipartConfigRecord] from a platform channel map.
             *
             * @param map 原始参数映射 / Raw argument map.
             * @return 钳位后的配置记录 / Clamped [MultipartConfigRecord].
             */
            fun fromMap(map: Map<*, *>?): MultipartConfigRecord {
                if (map == null) return MultipartConfigRecord()
                val baseDelay = ((map["retryBaseDelayMs"] as? Number)?.toLong() ?: 500L).coerceAtLeast(100L)
                val maxDelay = ((map["retryMaxDelayMs"] as? Number)?.toLong() ?: 5000L).coerceAtLeast(baseDelay)
                return MultipartConfigRecord(
                    enabled = map["enabled"] as? Boolean ?: true,
                    threadsPerTask = ((map["threadsPerTask"] as? Number)?.toInt() ?: 3).coerceIn(1, 16),
                    minFileSizeBytes = ((map["minFileSizeBytes"] as? Number)?.toLong() ?: (2L * 1024L * 1024L)).coerceAtLeast(0L),
                    minChunkSizeBytes = ((map["minChunkSizeBytes"] as? Number)?.toLong() ?: (512L * 1024L)).coerceAtLeast(1L),
                    maxChunkSizeBytes = ((map["maxChunkSizeBytes"] as? Number)?.toLong() ?: 0L).coerceAtLeast(0L),
                    probeStrategy = map["probeStrategy"] as? String ?: "rangeGet",
                    chunkMaxRetries = ((map["chunkMaxRetries"] as? Number)?.toInt() ?: 3).coerceAtLeast(0),
                    retryBaseDelayMs = baseDelay,
                    retryMaxDelayMs = maxDelay,
                    fallbackToSingleStream = map["fallbackToSingleStream"] as? Boolean ?: true,
                    validateRangeConsistency = map["validateRangeConsistency"] as? Boolean ?: true,
                    preallocateFile = map["preallocateFile"] as? Boolean ?: true
                )
            }

            /**
             * 从持久化 JSON 解析 [MultipartConfigRecord]。
             *
             * Deserializes a [MultipartConfigRecord] from JSON.
             *
             * @param obj JSON 对象，可为空 / Nullable [JSONObject].
             * @return 解析后的配置，为空时返回 `null` / Parsed config, or `null`.
             */
            fun fromJson(obj: JSONObject?): MultipartConfigRecord? {
                if (obj == null) return null
                val baseDelay = obj.optLong("retryBaseDelayMs", 500L).coerceAtLeast(100L)
                val maxDelay = obj.optLong("retryMaxDelayMs", 5000L).coerceAtLeast(baseDelay)
                return MultipartConfigRecord(
                    enabled = obj.optBoolean("enabled", true),
                    threadsPerTask = obj.optInt("threadsPerTask", 3).coerceIn(1, 16),
                    minFileSizeBytes = obj.optLong("minFileSizeBytes", 2L * 1024L * 1024L).coerceAtLeast(0L),
                    minChunkSizeBytes = obj.optLong("minChunkSizeBytes", 512L * 1024L).coerceAtLeast(1L),
                    maxChunkSizeBytes = obj.optLong("maxChunkSizeBytes", 0L).coerceAtLeast(0L),
                    probeStrategy = obj.optString("probeStrategy", "rangeGet"),
                    chunkMaxRetries = obj.optInt("chunkMaxRetries", 3).coerceAtLeast(0),
                    retryBaseDelayMs = baseDelay,
                    retryMaxDelayMs = maxDelay,
                    fallbackToSingleStream = obj.optBoolean("fallbackToSingleStream", true),
                    validateRangeConsistency = obj.optBoolean("validateRangeConsistency", true),
                    preallocateFile = obj.optBoolean("preallocateFile", true)
                )
            }
        }
    }

    /**
     * 单个下载分片的运行时与持久化状态记录。
     *
     * Runtime and persisted state record for an individual download chunk.
     *
     * @property index 从 0 开始的分片序号 / Zero-based chunk index.
     * @property startByte 分片起始字节偏移（含） / Inclusive start byte offset.
     * @property endByte 分片结束字节偏移（含） / Inclusive end byte offset.
     * @property downloadedBytes 已写入磁盘的字节数 / Number of bytes written to disk.
     * @property status 当前分片生命周期状态 / Current chunk lifecycle status.
     * @property retryCount 已执行的重试次数 / Number of retries attempted.
     */
    internal data class ChunkRecord(
        val index: Int,
        val startByte: Long,
        val endByte: Long,
        @Volatile var downloadedBytes: Long = 0L,
        @Volatile var status: String = "pending",
        @Volatile var retryCount: Int = 0
    ) {
        /** 该分片总字节数 / Total byte length of this chunk. */
        val totalBytes: Long
            get() = if (endByte >= startByte) (endByte - startByte + 1L) else 0L

        /** 该分片是否已完成 / Whether this chunk is completed. */
        val isCompleted: Boolean
            get() = status == "completed" || (totalBytes > 0L && downloadedBytes >= totalBytes)

        /**
         * 序列化为平台通道映射。
         *
         * Serializes this chunk into a platform channel map.
         *
         * @return 平台通道映射 / Channel map.
         */
        fun toMap(): Map<String, Any> = mapOf(
            "index" to index,
            "startByte" to startByte,
            "endByte" to endByte,
            "downloadedBytes" to downloadedBytes,
            "status" to status,
            "retryCount" to retryCount
        )

        /**
         * 序列化为 JSON 对象。
         *
         * Serializes this chunk into a [JSONObject].
         *
         * @return JSON 对象 / Serialized [JSONObject].
         */
        fun toJson(): JSONObject = JSONObject().apply {
            put("index", index)
            put("startByte", startByte)
            put("endByte", endByte)
            put("downloadedBytes", downloadedBytes)
            put("status", status)
            put("retryCount", retryCount)
        }

        companion object {
            /**
             * 从 JSON 对象反序列化 [ChunkRecord]。
             *
             * Deserializes a [ChunkRecord] from a [JSONObject].
             *
             * @param obj JSON 对象 / Source [JSONObject].
             * @return 解析后的 [ChunkRecord] / Parsed [ChunkRecord].
             */
            fun fromJson(obj: JSONObject): ChunkRecord = ChunkRecord(
                index = obj.optInt("index", 0),
                startByte = obj.optLong("startByte", 0L),
                endByte = obj.optLong("endByte", -1L),
                downloadedBytes = max(0L, obj.optLong("downloadedBytes", 0L)),
                status = obj.optString("status", "pending"),
                retryCount = max(0, obj.optInt("retryCount", 0))
            )
        }
    }

    /**
     * `.part.meta` Sidecar 分片元数据持久化结构。
     *
     * Sidecar `.part.meta` structure storing chunk ranges and checkpoints for safe resumption.
     *
     * @property version 元数据格式版本号 / Metadata schema version.
     * @property url 关联的下载 URL / Associated download URL.
     * @property totalBytes 文件总字节数 / Total file size in bytes.
     * @property eTag 服务端 `ETag` 校验标识 / Server `ETag` validator.
     * @property lastModified 服务端 `Last-Modified` 校验标识 / Server `Last-Modified` validator.
     * @property chunks 有序分片区间与断点列表 / Ordered list of chunk ranges and checkpoints.
     */
    private data class SidecarMetadata(
        val version: Int,
        val url: String,
        val totalBytes: Long,
        val eTag: String?,
        val lastModified: String?,
        val chunks: List<ChunkRecord>
    ) {
        /**
         * 校验元数据是否与目标 URL 匹配且分片区间严格连续覆盖 `[0, totalBytes - 1]`。
         *
         * Validates that metadata matches [expectedUrl] and chunks contiguously cover `[0, totalBytes - 1]`.
         *
         * @param expectedUrl 期望的下载 URL / Expected download URL.
         * @return 合法返回 `true` / `true` if valid and safe to resume.
         */
        fun isValidFor(expectedUrl: String): Boolean {
            if (url != expectedUrl || totalBytes <= 0L || chunks.isEmpty()) return false
            var expectedStart = 0L
            for (c in chunks) {
                if (c.startByte != expectedStart || c.endByte < c.startByte) return false
                if (c.downloadedBytes < 0L || c.downloadedBytes > c.totalBytes) return false
                expectedStart = c.endByte + 1L
            }
            return expectedStart == totalBytes
        }

        /**
         * 序列化为 JSON 对象。
         *
         * Serializes this sidecar metadata into a [JSONObject].
         *
         * @return JSON 对象 / Serialized [JSONObject].
         */
        fun toJson(): JSONObject = JSONObject().apply {
            put("version", version)
            put("url", url)
            put("totalBytes", totalBytes)
            if (eTag != null) put("eTag", eTag)
            if (lastModified != null) put("lastModified", lastModified)
            put("chunkCount", chunks.size)
            val arr = JSONArray()
            for (c in chunks) arr.put(c.toJson())
            put("chunks", arr)
        }

        companion object {
            /**
             * 从 JSON 对象反序列化 [SidecarMetadata]。
             *
             * Deserializes [SidecarMetadata] from a [JSONObject].
             *
             * @param obj JSON 对象 / Source [JSONObject].
             * @return 解析后的 [SidecarMetadata] / Parsed [SidecarMetadata].
             */
            fun fromJson(obj: JSONObject): SidecarMetadata {
                val arr = obj.optJSONArray("chunks")
                val list = mutableListOf<ChunkRecord>()
                if (arr != null) {
                    for (i in 0 until arr.length()) {
                        val cObj = arr.optJSONObject(i) ?: continue
                        list.add(ChunkRecord.fromJson(cObj))
                    }
                }
                return SidecarMetadata(
                    version = obj.optInt("version", 1),
                    url = obj.optString("url", ""),
                    totalBytes = obj.optLong("totalBytes", -1L),
                    eTag = obj.optString("eTag", "").takeIf { it.isNotEmpty() },
                    lastModified = obj.optString("lastModified", "").takeIf { it.isNotEmpty() },
                    chunks = list
                )
            }
        }
    }

    /**
     * 单任务系统通知配置记录。
     *
     * Per-task system notification configuration record.
     *
     * @property enabled 是否为该任务展示系统通知 / Whether system notifications are enabled for this task.
     * @property title 自定义通知标题 / Optional custom notification title.
     * @property runningBody 下载中通知正文模板 / Optional running notification body template.
     * @property completedBody 完成通知正文 / Optional completion notification body.
     * @property failedBody 失败通知正文 / Optional failure notification body.
     * @property showProgress 是否展示确定进度条 / Whether to show a determinate progress bar.
     */
    private data class NotificationConfigRecord(
        val enabled: Boolean,
        val title: String?,
        val runningBody: String?,
        val completedBody: String?,
        val failedBody: String?,
        val showProgress: Boolean
    ) {
        /**
         * 序列化为平台通道映射。
         *
         * Serializes this notification config into a platform channel map.
         *
         * @return 平台通道键值映射 / Platform channel key-value map.
         */
        fun toMap(): Map<String, Any?> = mapOf(
            "enabled" to enabled,
            "title" to title,
            "runningBody" to runningBody,
            "completedBody" to completedBody,
            "failedBody" to failedBody,
            "showProgress" to showProgress
        )

        /**
         * 序列化为 JSON 对象。
         *
         * Serializes this notification config into a [JSONObject].
         *
         * @return 序列化后的 JSON 对象 / Serialized [JSONObject].
         */
        fun toJson(): JSONObject = JSONObject().apply {
            put("enabled", enabled)
            put("title", title)
            put("runningBody", runningBody)
            put("completedBody", completedBody)
            put("failedBody", failedBody)
            put("showProgress", showProgress)
        }

        companion object {
            /**
             * 从 JSON 对象反序列化通知配置。
             *
             * Deserializes a [NotificationConfigRecord] from a [JSONObject].
             *
             * @param obj 源 JSON 对象，可为空 / Source [JSONObject], or `null` for defaults.
             * @return 解析后的通知配置 / Parsed [NotificationConfigRecord].
             */
            fun fromJson(obj: JSONObject?): NotificationConfigRecord {
                if (obj == null) {
                    return NotificationConfigRecord(true, null, null, null, null, true)
                }
                return NotificationConfigRecord(
                    enabled = obj.optBoolean("enabled", true),
                    title = obj.optString("title", "").takeIf { it.isNotEmpty() },
                    runningBody = obj.optString("runningBody", "").takeIf { it.isNotEmpty() },
                    completedBody = obj.optString("completedBody", "").takeIf { it.isNotEmpty() },
                    failedBody = obj.optString("failedBody", "").takeIf { it.isNotEmpty() },
                    showProgress = obj.optBoolean("showProgress", true)
                )
            }
        }
    }

    /**
     * 结构化下载错误记录。
     *
     * Structured download error record.
     *
     * @property code 机器可读错误码 / Machine-readable error code.
     * @property message 人类可读错误详情 / Human-readable diagnostic error message.
     * @property httpStatusCode 可选的 HTTP 状态码 / Optional HTTP status code.
     * @property isRecoverable 是否可通过重试或续传恢复 / Whether the error is recoverable.
     */
    private data class ErrorRecord(
        val code: String,
        val message: String,
        val httpStatusCode: Int?,
        val isRecoverable: Boolean
    ) {
        /**
         * 序列化为平台通道映射。
         *
         * Serializes this error record into a platform channel map.
         *
         * @return 平台通道键值映射 / Platform channel key-value map.
         */
        fun toMap(): Map<String, Any?> = mapOf(
            "code" to code,
            "message" to message,
            "httpStatusCode" to httpStatusCode,
            "isRecoverable" to isRecoverable
        )

        /**
         * 序列化为 JSON 对象。
         *
         * Serializes this error record into a [JSONObject].
         *
         * @return 序列化后的 JSON 对象 / Serialized [JSONObject].
         */
        fun toJson(): JSONObject = JSONObject().apply {
            put("code", code)
            put("message", message)
            if (httpStatusCode != null) put("httpStatusCode", httpStatusCode)
            put("isRecoverable", isRecoverable)
        }

        companion object {
            /**
             * 从 JSON 对象反序列化错误记录。
             *
             * Deserializes an [ErrorRecord] from a [JSONObject].
             *
             * @param obj 源 JSON 对象，可为空 / Source [JSONObject], or `null`.
             * @return 解析后的错误记录，为空时返回 `null` / Parsed [ErrorRecord], or `null` if absent.
             */
            fun fromJson(obj: JSONObject?): ErrorRecord? {
                if (obj == null) return null
                return ErrorRecord(
                    code = obj.optString("code", "unknown_error"),
                    message = obj.optString("message", "Unknown error"),
                    httpStatusCode = if (obj.has("httpStatusCode")) obj.optInt("httpStatusCode") else null,
                    isRecoverable = obj.optBoolean("isRecoverable", true)
                )
            }
        }
    }

    /**
     * 完整下载任务的内存与持久化记录。
     *
     * Full in-memory and persisted record of a download task.
     *
     * @property taskId 任务唯一标识符 / Unique task identifier.
     * @property url 远程下载地址 / Remote source URL.
     * @property saveDirectory 解析后的保存目录 / Resolved save directory.
     * @property fileName 解析后的目标文件名 / Resolved destination file name.
     * @property savePath 完整目标文件路径 / Full destination file path.
     * @property status 当前任务生命周期状态 / Current lifecycle status string.
     * @property group 任务逻辑分组名 / Logical group name.
     * @property priority 队列调度优先级 / Queue scheduling priority.
     * @property conflictResolution 文件冲突解决策略 / File conflict resolution policy.
     * @property method HTTP 请求方法 / HTTP request method.
     * @property postBody 可选 POST 请求体 / Optional POST body payload.
     * @property downloadedBytes 已写入磁盘的总字节数 / Total bytes written to disk.
     * @property totalBytes 预期总字节数，未知为 `-1` / Expected total file size in bytes, or `-1` if unknown.
     * @property progress 归一化下载进度 / Normalized download progress.
     * @property bytesPerSecond 平滑下载速率（字节/秒） / Smoothed download speed in bytes per second.
     * @property estimatedRemainingMs 预估剩余耗时（毫秒） / Estimated remaining time in milliseconds.
     * @property retryCount 已执行的重试次数 / Number of retries attempted.
     * @property maxRetries 最大自动重试次数 / Maximum automatic retries.
     * @property supportsResume 是否支持断点续传 / Whether resume is supported.
     * @property allowPause 是否允许暂停 / Whether pausing is allowed.
     * @property requiresUnmeteredNetwork 是否要求非计费网络 / Whether unmetered network is required.
     * @property expectedChecksum 可选预期校验和 / Optional expected checksum.
     * @property checksumAlgorithm 校验和算法 / Checksum algorithm.
     * @property computedChecksum 实际计算得到的校验和 / Actual computed checksum.
     * @property mimeType 服务端报告的 MIME 类型 / Server-reported MIME type.
     * @property eTag 服务端 `ETag` 标识 / Server `ETag` validator.
     * @property lastModified 服务端 `Last-Modified` 标识 / Server `Last-Modified` validator.
     * @property error 失败错误记录 / Structured error details when failed.
     * @property createdAtMs 创建时间戳（毫秒） / Creation epoch timestamp in milliseconds.
     * @property updatedAtMs 最近更新时间戳（毫秒） / Last update epoch timestamp in milliseconds.
     * @property completedAtMs 完成时间戳（毫秒） / Completion epoch timestamp in milliseconds.
     * @property headers 自定义 HTTP 请求头 / Custom HTTP headers.
     * @property metadata 自定义元数据映射 / Custom persisted metadata.
     * @property notificationConfig 单任务系统通知配置 / Per-task notification configuration.
     * @property multipartConfig 可选单任务分片下载覆写配置 / Optional per-task multipart configuration override.
     * @property maxBytesPerSecond 可选单任务限速（字节/秒） / Optional per-task bandwidth limit.
     * @property retryBaseDelayMs 可选单任务重试基准延迟（毫秒） / Optional per-task retry base delay.
     * @property expectedFileSize 可选预期文件总字节数 / Optional expected total file size.
     * @property isMultipart 当前是否采用分片并发下载 / Whether multipart mode is active.
     * @property chunkCount 分片总数 / Total number of chunks.
     * @property activeChunkCount 当前活跃分片数 / Number of actively downloading chunks.
     * @property chunks 各分片状态与进度快照列表 / Mutable list of chunk records.
     */
    private data class TaskRecord(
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
        /**
         * 将任务快照序列化为平台通道映射（含 v1.1.0 分片字段）。
         *
         * Serializes this task snapshot into a platform channel map including v1.1.0 multipart fields.
         *
         * @return 平台通道映射 / Platform channel map.
         */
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

        /**
         * 序列化为持久化 JSON 对象。
         *
         * Serializes this task into a [JSONObject] for disk persistence.
         *
         * @return JSON 对象 / Serialized [JSONObject].
         */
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
            /**
             * 从持久化 JSON 对象反序列化 [TaskRecord]（完全兼容旧版数据）。
             *
             * Deserializes a [TaskRecord] from JSON with full backward compatibility.
             *
             * @param obj JSON 对象 / Source [JSONObject].
             * @return 解析后的 [TaskRecord] / Parsed [TaskRecord].
             */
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

    /**
     * 插件伴生常量定义。
     *
     * Plugin companion constants.
     */
    companion object {
        private const val REQUEST_CODE_NOTIFICATIONS = 48102
        private const val DEFAULT_USER_AGENT = "XueHuaNativeBackgroundDownloader/1.1.0"
    }
}
