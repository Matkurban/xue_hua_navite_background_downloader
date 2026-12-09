package com.kurban.xue_hua_navite_background_downloader

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import com.kurban.xue_hua_navite_background_downloader.models.ChunkRecord
import com.kurban.xue_hua_navite_background_downloader.models.MultipartConfigRecord
import com.kurban.xue_hua_navite_background_downloader.models.NotificationConfigRecord
import com.kurban.xue_hua_navite_background_downloader.models.TaskRecord
import com.kurban.xue_hua_navite_background_downloader.network.BandwidthLimiter
import com.kurban.xue_hua_navite_background_downloader.network.ConnectionPermitPool
import com.kurban.xue_hua_navite_background_downloader.network.HttpConnectionHelper
import com.kurban.xue_hua_navite_background_downloader.network.NetworkConstraintChecker
import com.kurban.xue_hua_navite_background_downloader.notification.DownloadNotificationManager
import com.kurban.xue_hua_navite_background_downloader.service.ServiceDispatcher
import com.kurban.xue_hua_navite_background_downloader.storage.DownloadFileHelper
import com.kurban.xue_hua_navite_background_downloader.storage.SidecarMetadataStore
import com.kurban.xue_hua_navite_background_downloader.storage.TaskPersistenceStore
import com.kurban.xue_hua_navite_background_downloader.worker.DownloadTaskExecutor
import com.kurban.xue_hua_navite_background_downloader.worker.WorkerControl
import io.flutter.embedding.engine.plugins.FlutterPlugin
import io.flutter.embedding.engine.plugins.activity.ActivityAware
import io.flutter.embedding.engine.plugins.activity.ActivityPluginBinding
import io.flutter.plugin.common.EventChannel
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import io.flutter.plugin.common.MethodChannel.MethodCallHandler
import io.flutter.plugin.common.MethodChannel.Result
import io.flutter.plugin.common.PluginRegistry
import java.io.File
import java.util.UUID
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean

class XueHuaNaviteBackgroundDownloaderPlugin :
    FlutterPlugin,
    MethodCallHandler,
    EventChannel.StreamHandler,
    ActivityAware,
    PluginRegistry.RequestPermissionsResultListener {

    private var methodChannel: MethodChannel? = null
    private var eventChannel: EventChannel? = null
    internal lateinit var applicationContext: Context

    private var activity: Activity? = null
    private var activityBinding: ActivityPluginBinding? = null
    private val permissionLock = Any()
    private val pendingPermissionResults = mutableListOf<Result>()
    private var isPermissionRequestInFlight: Boolean = false

    private val mainHandler by lazy { Handler(Looper.getMainLooper()) }
    internal var mainThreadPoster: (Runnable) -> Unit = { mainHandler.post(it) }
    internal var sdkIntProvider: () -> Int = { Build.VERSION.SDK_INT }
    internal var foregroundServiceDispatcher: ServiceDispatcher? = null

    @Volatile
    private var eventSink: EventChannel.EventSink? = null

    private val tasks = ConcurrentHashMap<String, TaskRecord>()
    private val activeWorkers = ConcurrentHashMap<String, WorkerControl>()
    private val startupInterruptedTaskIds = ConcurrentHashMap.newKeySet<String>()
    private val queueLock = Any()
    private val executorLock = Any()
    private var workerPool: ExecutorService? = null
    private var controlExecutor: ExecutorService? = null
    private val detached = AtomicBoolean(false)

    @Volatile private var maxConcurrentTasks: Int = 3
    @Volatile private var connectTimeoutMs: Int = 15000
    @Volatile private var readTimeoutMs: Int = 30000
    @Volatile private var progressUpdateIntervalMs: Long = 250L
    @Volatile private var enableNotifications: Boolean = true
    @Volatile private var notificationChannelId: String = "xue_hua_background_downloader"
    @Volatile private var notificationChannelName: String = "Background Downloads"
    @Volatile private var userAgent: String? = DEFAULT_USER_AGENT
    @Volatile private var autoResumeOnStartup: Boolean = false
    @Volatile private var defaultHeaders: Map<String, String> = emptyMap()
    @Volatile private var multipartConfig: MultipartConfigRecord = MultipartConfigRecord()
    @Volatile private var maxTotalConnections: Int = 12
    @Volatile private var maxBytesPerSecond: Long = 0L
    @Volatile private var bufferSizeBytes: Int = 64 * 1024
    @Volatile private var checkDiskSpace: Boolean = true
    @Volatile private var maxRedirects: Int = 10

    private val connectionPool = ConnectionPermitPool(12)
    private val globalBandwidthLimiter = BandwidthLimiter(0L)
    private val sidecarStore = SidecarMetadataStore()
    private val fileHelper = DownloadFileHelper(
        contextProvider = { applicationContext },
        sdkIntProvider = { sdkIntProvider() }
    )
    private val persistenceStore = TaskPersistenceStore(
        contextProvider = { applicationContext },
        sidecarStore = sidecarStore
    )
    private val httpHelper = HttpConnectionHelper(
        defaultUserAgent = DEFAULT_USER_AGENT,
        connectTimeoutProvider = { connectTimeoutMs },
        readTimeoutProvider = { readTimeoutMs },
        userAgentProvider = { userAgent }
    )
    private val networkChecker = NetworkConstraintChecker(
        contextProvider = { applicationContext },
        sdkIntProvider = { sdkIntProvider() }
    )
    private val notificationManager = DownloadNotificationManager(
        contextProvider = { applicationContext },
        sdkIntProvider = { sdkIntProvider() },
        channelIdProvider = { notificationChannelId },
        channelNameProvider = { notificationChannelName },
        globalEnabledProvider = { enableNotifications }
    )
    private val taskExecutor = DownloadTaskExecutor(
        tasks = tasks,
        queueLock = queueLock,
        connectionPool = connectionPool,
        globalBandwidthLimiter = globalBandwidthLimiter,
        httpHelper = httpHelper,
        networkChecker = networkChecker,
        fileHelper = fileHelper,
        sidecarStore = sidecarStore,
        notificationManager = notificationManager,
        collectReservedPaths = { collectReservedPaths(it) },
        workerPoolProvider = { getWorkerPool() },
        detachedProvider = { detached.get() },
        multipartConfigProvider = { multipartConfig },
        progressIntervalProvider = { progressUpdateIntervalMs },
        bufferSizeProvider = { bufferSizeBytes },
        checkDiskSpaceProvider = { checkDiskSpace },
        maxRedirectsProvider = { maxRedirects },
        onTaskUpdate = { emitTaskUpdate(it) },
        onPersist = { persistenceStore.persistTasks(tasks.values) },
        onFinishWorker = { record, control -> finishWorker(record, control) }
    )

    private fun getWorkerPool(): ExecutorService = synchronized(executorLock) {
        if (detached.get()) {
            throw IllegalStateException("Plugin is detached from engine")
        }
        val current = workerPool
        if (current != null && !current.isShutdown) current
        else Executors.newCachedThreadPool().also { workerPool = it }
    }

    private fun getControlExecutor(): ExecutorService = synchronized(executorLock) {
        if (detached.get()) {
            throw IllegalStateException("Plugin is detached from engine")
        }
        val current = controlExecutor
        if (current != null && !current.isShutdown) current
        else Executors.newSingleThreadExecutor().also { controlExecutor = it }
    }

    internal fun executeControlAsync(result: Result, block: () -> Any?) {
        try {
            getControlExecutor().execute {
                try {
                    val value = block()
                    mainThreadPoster(Runnable { result.success(value) })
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

    override fun onAttachedToEngine(flutterPluginBinding: FlutterPlugin.FlutterPluginBinding) {
        detached.set(false)
        applicationContext = flutterPluginBinding.applicationContext
        methodChannel = MethodChannel(
            flutterPluginBinding.binaryMessenger,
            "com.kurban.xue_hua_navite_background_downloader/methods"
        )
        methodChannel?.setMethodCallHandler(this)

        eventChannel = EventChannel(
            flutterPluginBinding.binaryMessenger,
            "com.kurban.xue_hua_navite_background_downloader/events"
        )
        eventChannel?.setStreamHandler(this)

        notificationManager.ensureNotificationChannel()
        loadPersistedTasks()
        if (autoResumeOnStartup) {
            scheduleQueue()
        }
    }

    override fun onDetachedFromEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        detached.set(true)
        methodChannel?.setMethodCallHandler(null)
        eventChannel?.setStreamHandler(null)
        eventSink = null

        val workers = synchronized(queueLock) {
            activeWorkers.values.toList().also { activeWorkers.clear() }
        }
        for (worker in workers) {
            worker.pause()
        }
        synchronized(executorLock) {
            workerPool?.shutdownNow()
            workerPool = null
            controlExecutor?.shutdownNow()
            controlExecutor = null
        }

        val dispatcher = foregroundServiceDispatcher
            ?: if (::applicationContext.isInitialized) {
                XueHuaDownloadForegroundService.defaultDispatcher(applicationContext)
            } else {
                null
            }
        if (dispatcher != null) {
            XueHuaDownloadForegroundService.syncServiceState(
                shouldRun = false,
                channelId = notificationChannelId,
                channelName = notificationChannelName,
                activeCount = 0,
                dispatcher = dispatcher
            )
        }
    }

    override fun onListen(arguments: Any?, events: EventChannel.EventSink?) {
        eventSink = events
    }

    override fun onCancel(arguments: Any?) {
        eventSink = null
    }

    override fun onAttachedToActivity(binding: ActivityPluginBinding) {
        activityBinding = binding
        activity = binding.activity
        binding.addRequestPermissionsResultListener(this)
    }

    override fun onDetachedFromActivityForConfigChanges() {
        activityBinding?.removeRequestPermissionsResultListener(this)
        activityBinding = null
        activity = null
        completePendingPermissionResults(false)
    }

    override fun onReattachedToActivityForConfigChanges(binding: ActivityPluginBinding) {
        activityBinding = binding
        activity = binding.activity
        binding.addRequestPermissionsResultListener(this)
    }

    override fun onDetachedFromActivity() {
        activityBinding?.removeRequestPermissionsResultListener(this)
        activityBinding = null
        activity = null
        completePendingPermissionResults(false)
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray
    ): Boolean {
        if (requestCode != REQUEST_CODE_NOTIFICATIONS) {
            return false
        }
        val granted = grantResults.isNotEmpty() && grantResults[0] == PackageManager.PERMISSION_GRANTED
        completePendingPermissionResults(granted)
        return true
    }

    private fun completePendingPermissionResults(granted: Boolean) {
        val resultsToComplete = synchronized(permissionLock) {
            isPermissionRequestInFlight = false
            pendingPermissionResults.toList().also { pendingPermissionResults.clear() }
        }
        if (resultsToComplete.isEmpty()) return
        for (pending in resultsToComplete) {
            pending.success(granted)
        }
    }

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
                notificationManager.ensureNotificationChannel()
                val idsToProcess = synchronized(queueLock) {
                    startupInterruptedTaskIds.toList().also { startupInterruptedTaskIds.clear() }
                }
                if (autoResumeOnStartup && idsToProcess.isNotEmpty()) {
                    val resumedRecords = mutableListOf<TaskRecord>()
                    for (id in idsToProcess) {
                        val rec = tasks[id] ?: continue
                        val transitioned = synchronized(rec) {
                            if (rec.status == "paused") {
                                rec.status = "queued"
                                rec.error = null
                                rec.updatedAtMs = System.currentTimeMillis()
                                true
                            } else {
                                false
                            }
                        }
                        if (transitioned) {
                            resumedRecords.add(rec)
                        }
                    }
                    if (resumedRecords.isNotEmpty()) {
                        persistenceStore.persistTasks(tasks.values)
                        for (rec in resumedRecords) {
                            emitTaskUpdate(rec)
                        }
                    }
                }
                scheduleQueue()
                result.success(null)
            }

            "getCapabilities" -> {
                val defaultDir = fileHelper.getDefaultDownloadDirectory().absolutePath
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
                        "taskStorePath" to persistenceStore.getPersistenceFile().absolutePath,
                        "supportsMultipartDownload" to true,
                        "maxThreadsPerTask" to 16,
                        "supportsBandwidthThrottling" to true
                    )
                )
            }

            "requestNotificationPermission" -> handleRequestNotificationPermission(result)

            "enqueue" -> {
                val args = call.arguments as? Map<*, *>
                if (args == null) {
                    result.error("invalid_arguments", "Expected request map", null)
                    return
                }
                executeControlAsync(result) {
                    val record = createOrResetTaskFromRequest(args)
                    scheduleQueue()
                    synchronized(record) { record.toMap() }
                }
            }

            "enqueueAll" -> {
                val args = call.arguments as? Map<*, *>
                val list = args?.get("requests") as? List<*> ?: emptyList<Any>()
                executeControlAsync(result) {
                    val created = mutableListOf<Map<String, Any?>>()
                    for (item in list) {
                        val reqMap = item as? Map<*, *> ?: continue
                        val record = createOrResetTaskFromRequest(reqMap)
                        created.add(synchronized(record) { record.toMap() })
                    }
                    scheduleQueue()
                    created
                }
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
                executeControlAsync(result) {
                    val updated = cancelInternal(taskId, deletePartial)
                    scheduleQueue()
                    updated?.let { synchronized(it) { it.toMap() } }
                }
            }

            "retry" -> {
                val taskId = call.argument<String>("taskId") ?: ""
                executeControlAsync(result) {
                    val updated = retryInternal(taskId)
                    scheduleQueue()
                    updated?.let { synchronized(it) { it.toMap() } }
                }
            }

            "removeTask" -> {
                val taskId = call.argument<String>("taskId") ?: ""
                val deleteFile = call.argument<Boolean>("deleteFile") ?: false
                executeControlAsync(result) {
                    val removed = removeTaskInternal(taskId, deleteFile)
                    scheduleQueue()
                    removed
                }
            }

            "pauseAll" -> {
                val group = call.argument<String>("group")
                executeControlAsync(result) {
                    val affected = mutableListOf<Map<String, Any?>>()
                    for (record in tasks.values) {
                        if (group != null && record.group != group) continue
                        startupInterruptedTaskIds.remove(record.taskId)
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
                executeControlAsync(result) {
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
                    affected
                }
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
                        notificationManager.cancelTaskNotification(record.taskId)
                        startupInterruptedTaskIds.remove(record.taskId)
                        iterator.remove()
                        count++
                    }
                }
                if (count > 0) {
                    persistenceStore.persistTasks(tasks.values)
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
        val act = activity
        if (act == null) {
            result.success(false)
            return
        }
        val shouldTriggerRequest = synchronized(permissionLock) {
            pendingPermissionResults.add(result)
            if (isPermissionRequestInFlight) {
                false
            } else {
                isPermissionRequestInFlight = true
                true
            }
        }
        if (shouldTriggerRequest) {
            act.requestPermissions(
                arrayOf(Manifest.permission.POST_NOTIFICATIONS),
                REQUEST_CODE_NOTIFICATIONS
            )
        }
    }

    private fun collectReservedPaths(excludeTaskId: String): Set<String> {
        val reserved = mutableSetOf<String>()
        for (existing in tasks.values) {
            if (existing.taskId == excludeTaskId) continue
            val (status, path) = synchronized(existing) { existing.status to existing.savePath }
            if (status != "completed" && status != "canceled" && status != "failed") {
                reserved.add(path)
                runCatching { File(path).canonicalPath }.getOrNull()?.let { reserved.add(it) }
            }
        }
        return reserved
    }

    private fun createOrResetTaskFromRequest(args: Map<*, *>): TaskRecord {
        val taskId = (args["taskId"] as? String)?.takeIf { it.isNotBlank() }
            ?: UUID.randomUUID().toString()
        startupInterruptedTaskIds.remove(taskId)
        val url = args["url"] as? String ?: ""
        val saveDirArg = (args["saveDirectory"] as? String)?.takeIf { it.isNotBlank() }
        val saveDirFile = if (saveDirArg != null) File(saveDirArg) else fileHelper.getDefaultDownloadDirectory()
        if (!saveDirFile.exists()) {
            saveDirFile.mkdirs()
        }

        val rawFileName = (args["fileName"] as? String)?.takeIf { it.isNotBlank() }
            ?: fileHelper.inferFileNameFromUrl(url)
        val sanitizedName = fileHelper.sanitizeFileName(rawFileName)
        val conflictResolution = args["conflictResolution"] as? String ?: "overwrite"

        val reqHeaders = (args["headers"] as? Map<*, *>)?.entries?.associate {
            it.key.toString() to (it.value?.toString() ?: "")
        } ?: emptyMap()
        val mergedHeaders = LinkedHashMap<String, String>(defaultHeaders).apply {
            putAll(reqHeaders)
        }

        val metadata = (args["metadata"] as? Map<*, *>)?.entries?.associate {
            it.key.toString() to (it.value?.toString() ?: "")
        } ?: emptyMap()

        val notifMap = args["notificationConfig"] as? Map<*, *>
        val notifConfig = NotificationConfigRecord(
            enabled = notifMap?.get("enabled") as? Boolean ?: true,
            title = notifMap?.get("title") as? String,
            runningBody = notifMap?.get("runningBody") as? String,
            completedBody = notifMap?.get("completedBody") as? String,
            failedBody = notifMap?.get("failedBody") as? String,
            showProgress = notifMap?.get("showProgress") as? Boolean ?: true
        )

        val rawTaskMultipart = args["multipartConfig"] as? Map<*, *>
        val taskMultipartConfig = if (rawTaskMultipart != null) {
            MultipartConfigRecord.fromMap(rawTaskMultipart)
        } else {
            null
        }
        val taskMaxBytesPerSecond = (args["maxBytesPerSecond"] as? Number)?.toLong()?.takeIf { it > 0L }
        val taskRetryBaseDelayMs = (args["retryBaseDelayMs"] as? Number)?.toLong()?.takeIf { it > 0L }
        val taskExpectedFileSize = (args["expectedFileSize"] as? Number)?.toLong()?.takeIf { it > 0L }

        retireWorker(taskId, deletePartial = true)

        val now = System.currentTimeMillis()
        val record = synchronized(queueLock) {
            val reserved = collectReservedPaths(excludeTaskId = taskId)
            val destFile = fileHelper.resolveDestinationFile(saveDirFile, sanitizedName, conflictResolution, reserved)
            val partFile = File("${destFile.absolutePath}.part")
            if (partFile.exists()) {
                runCatching { partFile.delete() }
            }
            sidecarStore.deleteSidecarFiles(destFile.absolutePath)

            val created = TaskRecord(
                taskId = taskId,
                url = url,
                saveDirectory = saveDirFile.absolutePath,
                fileName = destFile.name,
                savePath = destFile.absolutePath,
                status = "queued",
                group = (args["group"] as? String)?.takeIf { it.isNotBlank() } ?: "default",
                priority = args["priority"] as? String ?: "normal",
                conflictResolution = conflictResolution,
                method = (args["method"] as? String)?.uppercase() ?: "GET",
                postBody = args["postBody"] as? String,
                downloadedBytes = 0L,
                totalBytes = taskExpectedFileSize ?: -1L,
                progress = 0.0,
                bytesPerSecond = 0.0,
                estimatedRemainingMs = -1L,
                retryCount = 0,
                maxRetries = ((args["maxRetries"] as? Number)?.toInt() ?: 2).coerceAtLeast(0),
                supportsResume = args["allowPause"] as? Boolean ?: true,
                allowPause = args["allowPause"] as? Boolean ?: true,
                requiresUnmeteredNetwork = args["requiresUnmeteredNetwork"] as? Boolean ?: false,
                expectedChecksum = (args["expectedChecksum"] as? String)?.takeIf { it.isNotBlank() },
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
                multipartConfig = taskMultipartConfig,
                maxBytesPerSecond = taskMaxBytesPerSecond,
                retryBaseDelayMs = taskRetryBaseDelayMs,
                expectedFileSize = taskExpectedFileSize
            )
            tasks[taskId] = created
            created
        }
        persistenceStore.persistTasks(tasks.values)
        emitTaskUpdate(record)
        return record
    }

    private fun pauseInternal(taskId: String): TaskRecord? {
        startupInterruptedTaskIds.remove(taskId)
        val record = tasks[taskId] ?: return null

        val worker = synchronized(queueLock) {
            val shouldPause = synchronized(record) {
                if (record.status != "running" && record.status != "queued") {
                    return record
                }
                if (!record.allowPause) {
                    return record
                }
                record.status = "paused"
                record.bytesPerSecond = 0.0
                record.estimatedRemainingMs = -1L
                record.activeChunkCount = 0
                record.updatedAtMs = System.currentTimeMillis()
                true
            }
            if (!shouldPause) {
                return record
            }
            activeWorkers[taskId]
        }

        if (worker != null) {
            worker.pause()
            worker.awaitExit(5000L)
            synchronized(queueLock) {
                activeWorkers.remove(taskId, worker)
            }
        }

        val currentRecord = tasks[taskId]
        if (currentRecord !== record) {
            return currentRecord
        }
        val stillPaused = synchronized(record) {
            if (record.status != "paused") {
                false
            } else {
                persistenceStore.syncDownloadedBytesFromDiskLocked(record)
                record.bytesPerSecond = 0.0
                record.estimatedRemainingMs = -1L
                record.activeChunkCount = 0
                record.updatedAtMs = System.currentTimeMillis()
                true
            }
        }
        if (!stillPaused) {
            return record
        }
        persistenceStore.persistTasks(tasks.values)
        emitTaskUpdate(record)
        notificationManager.updateTaskNotification(record)
        updateForegroundServiceState()
        return record
    }

    private fun resumeInternal(taskId: String): TaskRecord? {
        startupInterruptedTaskIds.remove(taskId)
        val record = tasks[taskId] ?: return null
        val staleWorker = synchronized(queueLock) { activeWorkers[taskId] }
        if (staleWorker != null) {
            staleWorker.pause()
            staleWorker.awaitExit(5000L)
            synchronized(queueLock) {
                activeWorkers.remove(taskId, staleWorker)
            }
        }
        synchronized(record) {
            if (record.status != "paused") {
                return record
            }
            persistenceStore.syncDownloadedBytesFromDiskLocked(record)
            record.status = "queued"
            record.error = null
            record.updatedAtMs = System.currentTimeMillis()
        }
        persistenceStore.persistTasks(tasks.values)
        emitTaskUpdate(record)
        return record
    }

    private fun cancelInternal(taskId: String, deletePartialFile: Boolean): TaskRecord? {
        startupInterruptedTaskIds.remove(taskId)
        val record = tasks[taskId] ?: return null
        val worker = synchronized(queueLock) {
            synchronized(record) {
                if (record.status == "completed") {
                    return record
                }
                record.status = "canceled"
                record.bytesPerSecond = 0.0
                record.estimatedRemainingMs = -1L
                record.activeChunkCount = 0
                record.updatedAtMs = System.currentTimeMillis()
            }
            activeWorkers[taskId]
        }
        if (worker != null) {
            worker.cancel(deletePartial = deletePartialFile)
            worker.awaitExit(5000L)
            synchronized(queueLock) {
                activeWorkers.remove(taskId, worker)
            }
        }
        if (deletePartialFile) {
            val partFile = File("${record.savePath}.part")
            if (partFile.exists()) {
                runCatching { partFile.delete() }
            }
            sidecarStore.deleteSidecarFiles(record.savePath)
        }
        notificationManager.cancelTaskNotification(taskId)
        persistenceStore.persistTasks(tasks.values)
        emitTaskUpdate(record)
        updateForegroundServiceState()
        return record
    }

    private fun retryInternal(taskId: String): TaskRecord? {
        startupInterruptedTaskIds.remove(taskId)
        val record = tasks[taskId] ?: return null
        val canRetry = synchronized(record) {
            record.status == "failed" || record.status == "canceled"
        }
        if (!canRetry) return record

        retireWorker(taskId, deletePartial = false)

        synchronized(queueLock) {
            synchronized(record) {
                if (record.status != "failed" && record.status != "canceled") {
                    return record
                }
                if (record.conflictResolution == "uniqueName" && File(record.savePath).exists()) {
                    val reserved = collectReservedPaths(excludeTaskId = taskId)
                    val newDest = fileHelper.resolveDestinationFile(
                        File(record.saveDirectory),
                        fileHelper.sanitizeFileName(record.fileName),
                        "uniqueName",
                        reserved
                    )
                    record.fileName = newDest.name
                    record.savePath = newDest.absolutePath
                }
                record.status = "queued"
                record.retryCount = 0
                record.error = null
                record.computedChecksum = null
                record.completedAtMs = null
                record.bytesPerSecond = 0.0
                record.estimatedRemainingMs = -1L
                record.activeChunkCount = 0
                record.updatedAtMs = System.currentTimeMillis()
            }
        }
        persistenceStore.persistTasks(tasks.values)
        emitTaskUpdate(record)
        return record
    }

    private fun removeTaskInternal(taskId: String, deleteFile: Boolean): Boolean {
        startupInterruptedTaskIds.remove(taskId)
        val record = synchronized(queueLock) { tasks.remove(taskId) } ?: return false
        retireWorker(taskId, deletePartial = true)
        notificationManager.cancelTaskNotification(taskId)
        val partFile = File("${record.savePath}.part")
        if (partFile.exists()) {
            runCatching { partFile.delete() }
        }
        sidecarStore.deleteSidecarFiles(record.savePath)
        if (deleteFile) {
            val destFile = File(record.savePath)
            if (destFile.exists()) {
                runCatching { destFile.delete() }
            }
        }
        persistenceStore.persistTasks(tasks.values)
        updateForegroundServiceState()
        return true
    }

    private fun retireWorker(taskId: String, deletePartial: Boolean) {
        val worker = synchronized(queueLock) { activeWorkers[taskId] } ?: return
        worker.cancel(deletePartial = deletePartial)
        worker.awaitExit(5000L)
        synchronized(queueLock) {
            activeWorkers.remove(taskId, worker)
        }
    }

    internal fun scheduleQueue() {
        if (detached.get()) {
            return
        }
        val toStart = mutableListOf<Pair<TaskRecord, WorkerControl>>()
        synchronized(queueLock) {
            if (detached.get()) {
                return
            }
            val availableSlots = maxConcurrentTasks - activeWorkers.size
            if (availableSlots <= 0) {
                updateForegroundServiceState()
                return
            }

            val queued = tasks.values
                .filter { synchronized(it) { it.status == "queued" } }
                .sortedWith(
                    compareByDescending<TaskRecord> { priorityLevel(it.priority) }
                        .thenBy { it.createdAtMs }
                )

            for (record in queued) {
                if (toStart.size >= availableSlots) break
                if (activeWorkers.containsKey(record.taskId)) continue
                val started = synchronized(record) {
                    if (record.status != "queued") {
                        false
                    } else {
                        record.status = "running"
                        record.error = null
                        record.updatedAtMs = System.currentTimeMillis()
                        true
                    }
                }
                if (!started) continue
                val control = WorkerControl()
                activeWorkers[record.taskId] = control
                toStart.add(record to control)
            }
        }

        if (toStart.isNotEmpty()) {
            persistenceStore.persistTasks(tasks.values)
            var rolledBackAny = false
            for ((record, control) in toStart) {
                try {
                    val future = getWorkerPool().submit {
                        taskExecutor.executeDownload(record, control)
                    }
                    control.future = future
                    emitTaskUpdate(record)
                    notificationManager.updateTaskNotification(record)
                } catch (_: Exception) {
                    synchronized(queueLock) {
                        activeWorkers.remove(record.taskId, control)
                    }
                    synchronized(record) {
                        if (record.status == "running") {
                            record.status = if (detached.get()) "paused" else "queued"
                            record.updatedAtMs = System.currentTimeMillis()
                            rolledBackAny = true
                        }
                    }
                }
            }
            if (rolledBackAny) {
                persistenceStore.persistTasks(tasks.values)
            }
        }
        updateForegroundServiceState()
    }

    internal fun planChunks(totalBytes: Long, config: MultipartConfigRecord): List<ChunkRecord> =
        taskExecutor.planChunks(totalBytes, config)

    private fun finishWorker(record: TaskRecord, control: WorkerControl) {
        synchronized(queueLock) {
            activeWorkers.remove(record.taskId, control)
        }
        if (detached.get()) {
            return
        }
        updateForegroundServiceState()
        scheduleQueue()
    }

    private fun emitTaskUpdate(record: TaskRecord) {
        val sink = eventSink ?: return
        val snapshot = synchronized(record) { record.toMap() }
        mainThreadPoster(Runnable {
            try {
                sink.success(snapshot)
            } catch (_: Exception) {
            }
        })
    }

    private fun updateForegroundServiceState() {
        val activeCount = synchronized(queueLock) { activeWorkers.size }
        val dispatcher = foregroundServiceDispatcher
            ?: if (::applicationContext.isInitialized) {
                XueHuaDownloadForegroundService.defaultDispatcher(applicationContext)
            } else {
                return
            }
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = activeCount > 0,
            channelId = notificationChannelId,
            channelName = notificationChannelName,
            activeCount = activeCount,
            dispatcher = dispatcher
        )
    }

    internal fun loadPersistedTasks() {
        val loaded = persistenceStore.loadTasks()
        for (record in loaded) {
            if (record.status == "running" || record.status == "queued") {
                if (!autoResumeOnStartup) {
                    record.status = "paused"
                    startupInterruptedTaskIds.add(record.taskId)
                } else {
                    record.status = "queued"
                }
            }
            tasks[record.taskId] = record
        }
    }

    private fun priorityLevel(priority: String): Int = when (priority) {
        "critical" -> 3
        "high" -> 2
        "normal" -> 1
        "low" -> 0
        else -> 1
    }

    internal fun registerRunningTaskForTesting(
        taskId: String,
        savePath: String,
        onPause: (() -> Unit)? = null
    ): () -> Unit {
        val saveFile = File(savePath)
        val record = TaskRecord(
            taskId = taskId,
            url = "local://$taskId.bin",
            saveDirectory = saveFile.parent ?: fileHelper.getDefaultDownloadDirectory().absolutePath,
            fileName = saveFile.name,
            savePath = savePath,
            status = "running",
            group = "default",
            priority = "normal",
            conflictResolution = "overwrite",
            method = "GET",
            postBody = null,
            downloadedBytes = 0L,
            totalBytes = 1024L,
            progress = 0.0,
            bytesPerSecond = 0.0,
            estimatedRemainingMs = -1L,
            retryCount = 0,
            maxRetries = 1,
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
            createdAtMs = System.currentTimeMillis(),
            updatedAtMs = System.currentTimeMillis(),
            completedAtMs = null,
            headers = emptyMap(),
            metadata = emptyMap(),
            notificationConfig = NotificationConfigRecord(false, null, null, null, null, false)
        )
        val control = WorkerControl(onPause = onPause)
        tasks[taskId] = record
        activeWorkers[taskId] = control
        return {
            control.markExited()
            finishWorker(record, control)
        }
    }

    companion object {
        private const val REQUEST_CODE_NOTIFICATIONS = 48102
        private const val DEFAULT_USER_AGENT = "XueHuaNativeBackgroundDownloader/1.2.0"
    }
}
