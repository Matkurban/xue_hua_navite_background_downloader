package com.kurban.xue_hua_navite_background_downloader

import android.Manifest
import android.app.Activity
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import com.kurban.xue_hua_navite_background_downloader.models.ChunkRecord
import com.kurban.xue_hua_navite_background_downloader.models.SidecarMetadata
import com.kurban.xue_hua_navite_background_downloader.notification.DownloadNotificationManager
import com.kurban.xue_hua_navite_background_downloader.service.ServiceDispatcher
import com.kurban.xue_hua_navite_background_downloader.storage.SidecarMetadataStore
import com.kurban.xue_hua_navite_background_downloader.support.LocalHttpRequest
import com.kurban.xue_hua_navite_background_downloader.support.LocalTestHttpServer
import com.kurban.xue_hua_navite_background_downloader.support.RecordingDispatcher
import com.kurban.xue_hua_navite_background_downloader.support.TestableForegroundService
import io.flutter.embedding.engine.plugins.FlutterPlugin
import io.flutter.embedding.engine.plugins.activity.ActivityPluginBinding
import io.flutter.plugin.common.EventChannel
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import org.mockito.Mockito
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.File
import java.io.OutputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.security.MessageDigest
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicReference
import kotlin.io.path.createTempDirectory
import kotlin.test.AfterTest
import kotlin.test.BeforeTest
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNotNull
import kotlin.test.assertTrue

internal class XueHuaNaviteBackgroundDownloaderPluginTest {

    private lateinit var tempDir: File

    @BeforeTest
    fun setUp() {
        XueHuaDownloadForegroundService.resetStateForTesting()
        XueHuaDownloadForegroundService.mainThreadPoster = { it.run() }
        tempDir = createTempDirectory("xue_hua_downloader_test_").toFile()
    }

    @AfterTest
    fun tearDown() {
        XueHuaDownloadForegroundService.resetStateForTesting()
        tempDir.deleteRecursively()
    }

    @Test
    fun onMethodCall_unknownMethod_returnsNotImplemented() {
        val plugin = XueHuaNaviteBackgroundDownloaderPlugin()
        val call = MethodCall("unknownMethod", null)
        val mockResult: MethodChannel.Result = Mockito.mock(MethodChannel.Result::class.java)
        plugin.onMethodCall(call, mockResult)
        Mockito.verify(mockResult).notImplemented()
    }

    @Test
    fun configureThenEnqueue_neverStopsWhenServiceNotStarted_andStartsOnEnqueue() {
        val plugin = XueHuaNaviteBackgroundDownloaderPlugin()
        val mockContext = Mockito.mock(Context::class.java)
        Mockito.`when`(mockContext.filesDir).thenReturn(tempDir)
        plugin.applicationContext = mockContext
        plugin.sdkIntProvider = { 24 }
        plugin.mainThreadPoster = { it.run() }

        val recordedEvents = mutableListOf<String>()
        plugin.foregroundServiceDispatcher = object : ServiceDispatcher {
            override fun startService(channelId: String, channelName: String, activeCount: Int) {
                recordedEvents.add("start:$activeCount")
            }

            override fun stopService() {
                recordedEvents.add("stop")
            }
        }

        // configure() with activeCount == 0 must NOT dispatch start or stop.
        val configResult = Mockito.mock(MethodChannel.Result::class.java)
        plugin.onMethodCall(
            MethodCall("configure", mapOf("enableNotifications" to true, "maxConcurrentTasks" to 2)),
            configResult
        )
        Mockito.verify(configResult).success(null)
        assertTrue(recordedEvents.isEmpty(), "Expected no FGS calls on configure() when idle, got $recordedEvents")

        // cancel() on unknown task with activeCount == 0 must NOT dispatch stop.
        val cancelResult = Mockito.mock(MethodChannel.Result::class.java)
        plugin.onMethodCall(
            MethodCall("cancel", mapOf("taskId" to "non_existent")),
            cancelResult
        )
        assertTrue(recordedEvents.isEmpty(), "Expected no FGS calls on cancel() when idle, got $recordedEvents")

        // enqueue() immediately after configure() must start FGS without any prior ACTION_STOP.
        val enqueueLatch = java.util.concurrent.CountDownLatch(1)
        val enqueueResult = object : MethodChannel.Result {
            override fun success(result: Any?) {
                enqueueLatch.countDown()
            }
            override fun error(errorCode: String, errorMessage: String?, errorDetails: Any?) {
                enqueueLatch.countDown()
            }
            override fun notImplemented() {
                enqueueLatch.countDown()
            }
        }
        plugin.onMethodCall(
            MethodCall(
                "enqueue",
                mapOf(
                    "taskId" to "task_1",
                    "url" to "https://example.invalid/test.bin",
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "test.bin",
                    "maxRetries" to 0
                )
            ),
            enqueueResult
        )
        assertTrue(enqueueLatch.await(5, java.util.concurrent.TimeUnit.SECONDS), "Timed out waiting for async enqueue")
        assertTrue(
            recordedEvents.isNotEmpty() && recordedEvents.first().startsWith("start:"),
            "Expected first FGS event to be start:, got $recordedEvents"
        )
        assertFalse(
            recordedEvents.contains("stop"),
            "Expected no stopService() before onStartCommand fulfills startForeground(), got $recordedEvents"
        )
    }

    @Test
    fun enqueueThenInstantFinishBeforeOnStartCommand_callsStartForegroundThenStopSelfWithStartId() {
        val dispatcher = RecordingDispatcher()

        // 1. Worker starts -> request FGS start
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = true,
            channelId = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID,
            channelName = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME,
            activeCount = 1,
            dispatcher = dispatcher
        )
        assertEquals(listOf("start:1"), dispatcher.events)
        assertTrue(XueHuaDownloadForegroundService.isRequestedForTesting())
        assertFalse(XueHuaDownloadForegroundService.isForegroundRunningForTesting())

        // 2. Worker fails/completes/cancels immediately BEFORE onStartCommand runs
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = false,
            channelId = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID,
            channelName = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME,
            activeCount = 0,
            dispatcher = dispatcher
        )
        // Must NOT call stopService() prematurely; instead mark stopPending = true
        assertEquals(listOf("start:1"), dispatcher.events)
        assertTrue(XueHuaDownloadForegroundService.isStopPendingForTesting())

        // 3. System delivers onStartCommand for ACTION_START
        val service = TestableForegroundService()
        val intent = mockStartIntent()
        val returnMode = service.onStartCommand(intent, 0, 42)

        assertEquals(Service.START_NOT_STICKY, returnMode)
        assertEquals(
            listOf("startForeground", "stopForeground", "stopSelf(42)"),
            service.lifecycleCalls
        )
        assertFalse(XueHuaDownloadForegroundService.isRequestedForTesting())
        assertFalse(XueHuaDownloadForegroundService.isForegroundRunningForTesting())
        assertFalse(XueHuaDownloadForegroundService.isStopPendingForTesting())
    }

    @Test
    fun activeForegroundService_stoppedViaInProcessStopSelfWithStartId() {
        val dispatcher = RecordingDispatcher()
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = true,
            channelId = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID,
            channelName = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME,
            activeCount = 1,
            dispatcher = dispatcher
        )

        val service = TestableForegroundService()
        val returnMode = service.onStartCommand(mockStartIntent(), 0, 17)
        assertEquals(Service.START_NOT_STICKY, returnMode)
        assertEquals(listOf("startForeground"), service.lifecycleCalls)
        assertTrue(XueHuaDownloadForegroundService.isForegroundRunningForTesting())

        // Active count drops to 0 while running in foreground -> stops via in-process stopSelf(17)
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = false,
            channelId = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID,
            channelName = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME,
            activeCount = 0,
            dispatcher = dispatcher
        )
        assertEquals(
            listOf("startForeground", "stopForeground", "stopSelf(17)"),
            service.lifecycleCalls
        )
        assertEquals(listOf("start:1"), dispatcher.events)
    }

    @Test
    fun onStartCommand_nullIntent_stopsSelfWithStartIdWithoutStartForeground() {
        val service = TestableForegroundService()
        val returnMode = service.onStartCommand(null, 0, 7)

        assertEquals(Service.START_NOT_STICKY, returnMode)
        assertEquals(listOf("stopSelf(7)"), service.lifecycleCalls)
    }

    @Test
    fun onStartCommand_startForegroundThrows_stopsSelfWithStartIdAndResetsState() {
        val dispatcher = RecordingDispatcher()
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = true,
            channelId = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID,
            channelName = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME,
            activeCount = 1,
            dispatcher = dispatcher
        )

        val service = TestableForegroundService(throwOnStartForeground = true)
        val returnMode = service.onStartCommand(mockStartIntent(), 0, 9)

        assertEquals(Service.START_NOT_STICKY, returnMode)
        assertEquals(listOf("startForeground:throws", "stopSelf(9)"), service.lifecycleCalls)
        assertFalse(XueHuaDownloadForegroundService.isRequestedForTesting())
        assertFalse(XueHuaDownloadForegroundService.isForegroundRunningForTesting())
    }

    @Test
    fun onTimeout_stopsForegroundAndCallsStopSelfWithStartId() {
        val service = TestableForegroundService()
        service.onTimeout(15, 1)

        assertEquals(listOf("stopForeground", "stopSelf(15)"), service.lifecycleCalls)
    }

    @Test
    fun requestNotificationPermission_concurrentCalls_singlePromptAndSingleReplyPerResult() {
        val plugin = XueHuaNaviteBackgroundDownloaderPlugin()
        val mockContext = Mockito.mock(Context::class.java)
        Mockito.`when`(mockContext.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS))
            .thenReturn(PackageManager.PERMISSION_DENIED)
        plugin.applicationContext = mockContext
        plugin.sdkIntProvider = { 33 }

        val mockActivity = Mockito.mock(Activity::class.java)
        val mockBinding = Mockito.mock(ActivityPluginBinding::class.java)
        Mockito.`when`(mockBinding.activity).thenReturn(mockActivity)
        plugin.onAttachedToActivity(mockBinding)

        val result1 = Mockito.mock(MethodChannel.Result::class.java)
        val result2 = Mockito.mock(MethodChannel.Result::class.java)

        plugin.onMethodCall(MethodCall("requestNotificationPermission", null), result1)
        plugin.onMethodCall(MethodCall("requestNotificationPermission", null), result2)

        // System permission prompt should only be triggered once for concurrent calls.
        Mockito.verify(mockActivity, Mockito.times(1)).requestPermissions(
            arrayOf(Manifest.permission.POST_NOTIFICATIONS),
            48102
        )

        // Deliver permission grant result.
        val handled = plugin.onRequestPermissionsResult(
            48102,
            arrayOf(Manifest.permission.POST_NOTIFICATIONS),
            intArrayOf(PackageManager.PERMISSION_GRANTED)
        )
        assertTrue(handled)
        Mockito.verify(result1, Mockito.times(1)).success(true)
        Mockito.verify(result2, Mockito.times(1)).success(true)

        // A duplicate callback must not re-invoke either Result.
        plugin.onRequestPermissionsResult(
            48102,
            arrayOf(Manifest.permission.POST_NOTIFICATIONS),
            intArrayOf(PackageManager.PERMISSION_DENIED)
        )
        Mockito.verifyNoMoreInteractions(result1, result2)
    }

    @Test
    fun requestNotificationPermission_onDetachedFromActivity_completesPendingWithFalseOnce() {
        val plugin = XueHuaNaviteBackgroundDownloaderPlugin()
        val mockContext = Mockito.mock(Context::class.java)
        Mockito.`when`(mockContext.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS))
            .thenReturn(PackageManager.PERMISSION_DENIED)
        plugin.applicationContext = mockContext
        plugin.sdkIntProvider = { 33 }

        val mockActivity = Mockito.mock(Activity::class.java)
        val mockBinding = Mockito.mock(ActivityPluginBinding::class.java)
        Mockito.`when`(mockBinding.activity).thenReturn(mockActivity)
        plugin.onAttachedToActivity(mockBinding)

        val result1 = Mockito.mock(MethodChannel.Result::class.java)
        val result2 = Mockito.mock(MethodChannel.Result::class.java)

        plugin.onMethodCall(MethodCall("requestNotificationPermission", null), result1)
        plugin.onMethodCall(MethodCall("requestNotificationPermission", null), result2)

        // Detach activity before user responds to the system dialog.
        plugin.onDetachedFromActivity()

        Mockito.verify(result1, Mockito.times(1)).success(false)
        Mockito.verify(result2, Mockito.times(1)).success(false)

        // Late permission callback after detach must not double-reply.
        plugin.onRequestPermissionsResult(
            48102,
            arrayOf(Manifest.permission.POST_NOTIFICATIONS),
            intArrayOf(PackageManager.PERMISSION_GRANTED)
        )
        Mockito.verifyNoMoreInteractions(result1, result2)
    }

    @Test
    fun runningService_secondQueuedStartThenAllTasksFinish_onStartCommandStopsImmediately() {
        val dispatcher = RecordingDispatcher()
        // 1. Task 1 enters foreground with startId = 1.
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = true,
            channelId = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID,
            channelName = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME,
            activeCount = 1,
            dispatcher = dispatcher
        )
        val service = TestableForegroundService()
        assertEquals(Service.START_NOT_STICKY, service.onStartCommand(mockStartIntent(), 0, 1))
        assertTrue(XueHuaDownloadForegroundService.isForegroundRunningForTesting())

        // 2. Simulate an already-queued startId = 2 in AMS while all active tasks finish -> 0.
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = false,
            channelId = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID,
            channelName = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME,
            activeCount = 0,
            dispatcher = dispatcher
        )
        // startId = 1 stop executed; AMS still delivers the queued startId = 2.
        assertEquals(Service.START_NOT_STICKY, service.onStartCommand(mockStartIntent(), 0, 2))

        assertEquals(
            listOf(
                "startForeground",
                "stopForeground",
                "stopSelf(1)",
                "startForeground",
                "stopForeground",
                "stopSelf(2)"
            ),
            service.lifecycleCalls
        )
        assertFalse(XueHuaDownloadForegroundService.isRequestedForTesting())
        assertFalse(XueHuaDownloadForegroundService.isForegroundRunningForTesting())
        assertFalse(XueHuaDownloadForegroundService.isStopPendingForTesting())
    }

    @Test
    fun stopAndRestartInterleaving_staleMainThreadStopCallbackDoesNotStripForegroundState() {
        val postedMainRunnables = mutableListOf<Runnable>()
        XueHuaDownloadForegroundService.mainThreadPoster = { postedMainRunnables.add(it) }

        val dispatcher = RecordingDispatcher()
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = true,
            channelId = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID,
            channelName = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME,
            activeCount = 1,
            dispatcher = dispatcher
        )
        val service = TestableForegroundService()
        assertEquals(Service.START_NOT_STICKY, service.onStartCommand(mockStartIntent(), 0, 10))
        assertTrue(XueHuaDownloadForegroundService.isForegroundRunningForTesting())

        // Active count drops to 0 -> stop runnable is queued on main thread, not yet executed.
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = false,
            channelId = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID,
            channelName = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME,
            activeCount = 0,
            dispatcher = dispatcher
        )
        assertEquals(1, postedMainRunnables.size)

        // Before the queued stop runs, a new task starts.
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = true,
            channelId = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID,
            channelName = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME,
            activeCount = 1,
            dispatcher = dispatcher
        )

        // Now execute the stale main-thread stop callback -> must be a no-op.
        postedMainRunnables.forEach { it.run() }

        assertEquals(listOf("startForeground", "updateNotification(1)"), service.lifecycleCalls)
        assertTrue(XueHuaDownloadForegroundService.isRequestedForTesting())
        assertTrue(XueHuaDownloadForegroundService.isForegroundRunningForTesting())
        assertFalse(XueHuaDownloadForegroundService.isStopPendingForTesting())
    }

    @Test
    fun runningService_newTaskEnqueued_updatesSummaryNotificationWithoutRestartingService() {
        val dispatcher = RecordingDispatcher()
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = true,
            channelId = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID,
            channelName = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME,
            activeCount = 1,
            dispatcher = dispatcher
        )
        val service = TestableForegroundService()
        assertEquals(Service.START_NOT_STICKY, service.onStartCommand(mockStartIntent(), 0, 1))
        assertEquals(listOf("start:1"), dispatcher.events)

        // Second task becomes active while already running in foreground.
        XueHuaDownloadForegroundService.syncServiceState(
            shouldRun = true,
            channelId = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID,
            channelName = XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME,
            activeCount = 2,
            dispatcher = dispatcher
        )

        assertEquals(listOf("start:1"), dispatcher.events)
        assertEquals(listOf("startForeground", "updateNotification(2)"), service.lifecycleCalls)
    }

    @Test
    fun pausePreemptedByCancelDuringAwaitExit_doesNotOverwriteCanceledState_andControlErrorCompletesResult() {
        val plugin = XueHuaNaviteBackgroundDownloaderPlugin()
        val mockContext = Mockito.mock(Context::class.java)
        Mockito.`when`(mockContext.filesDir).thenReturn(tempDir)
        plugin.applicationContext = mockContext
        plugin.sdkIntProvider = { 24 }
        plugin.mainThreadPoster = { it.run() }
        plugin.foregroundServiceDispatcher = RecordingDispatcher()

        val emittedStatuses = CopyOnWriteArrayList<String>()
        plugin.onListen(null, object : EventChannel.EventSink {
            override fun success(event: Any?) {
                val map = event as? Map<*, *>
                val status = map?.get("status") as? String
                if (status != null) emittedStatuses.add(status)
            }
            override fun error(errorCode: String?, errorMessage: String?, errorDetails: Any?) {}
            override fun endOfStream() {}
        })

        val savePath = File(tempDir, "race.bin").absolutePath
        val partFile = File("$savePath.part")
        partFile.writeBytes(ByteArray(128))

        val pauseEnteredAwait = CountDownLatch(1)
        val releaseWorker = plugin.registerRunningTaskForTesting("task_race", savePath) {
            pauseEnteredAwait.countDown()
        }

        val pauseCompleted = CountDownLatch(1)
        var pauseReturnedStatus: String? = null
        val pauseResult = object : MethodChannel.Result {
            override fun success(result: Any?) {
                val map = result as? Map<*, *>
                pauseReturnedStatus = map?.get("status") as? String
                pauseCompleted.countDown()
            }
            override fun error(errorCode: String, errorMessage: String?, errorDetails: Any?) {
                pauseCompleted.countDown()
            }
            override fun notImplemented() {
                pauseCompleted.countDown()
            }
        }

        plugin.onMethodCall(MethodCall("pause", mapOf("taskId" to "task_race")), pauseResult)
        assertTrue(pauseEnteredAwait.await(3, TimeUnit.SECONDS), "pauseInternal should invoke control.pause()")

        // Queue cancel while pauseInternal is waiting for worker exit on serial controlExecutor.
        val cancelCompleted = CountDownLatch(1)
        var cancelReturnedStatus: String? = null
        val cancelResult = object : MethodChannel.Result {
            override fun success(result: Any?) {
                cancelReturnedStatus = (result as? Map<*, *>)?.get("status") as? String
                cancelCompleted.countDown()
            }
            override fun error(errorCode: String, errorMessage: String?, errorDetails: Any?) {
                cancelCompleted.countDown()
            }
            override fun notImplemented() {
                cancelCompleted.countDown()
            }
        }
        plugin.onMethodCall(
            MethodCall("cancel", mapOf("taskId" to "task_race", "deletePartialFile" to true)),
            cancelResult
        )

        // Allow worker exit so pauseInternal and serialized cancel finish cleanly.
        releaseWorker()
        assertTrue(pauseCompleted.await(3, TimeUnit.SECONDS), "pause Result must complete")
        assertTrue(cancelCompleted.await(3, TimeUnit.SECONDS), "cancel Result must complete")

        // Final task status must be canceled and not overwritten back to paused.
        assertEquals("paused", pauseReturnedStatus)
        assertEquals("canceled", cancelReturnedStatus)
        assertEquals("canceled", emittedStatuses.lastOrNull())

        // Verify controlExecutor exception path always completes Result with error.
        val errorLatch = CountDownLatch(1)
        var capturedErrorCode: String? = null
        var capturedErrorMessage: String? = null
        val errorResult = object : MethodChannel.Result {
            override fun success(result: Any?) { errorLatch.countDown() }
            override fun error(errorCode: String, errorMessage: String?, errorDetails: Any?) {
                capturedErrorCode = errorCode
                capturedErrorMessage = errorMessage
                errorLatch.countDown()
            }
            override fun notImplemented() { errorLatch.countDown() }
        }
        plugin.executeControlAsync(errorResult) {
            throw IllegalStateException("simulated_control_failure")
        }
        assertTrue(errorLatch.await(3, TimeUnit.SECONDS), "control error Result must not hang")
        assertEquals("control_error", capturedErrorCode)
        assertEquals("simulated_control_failure", capturedErrorMessage)
    }

    @Test
    fun onDetachedFromEngine_withQueuedTasksAndExitingWorker_doesNotRespawnWorkerOrForegroundService() {
        val plugin = XueHuaNaviteBackgroundDownloaderPlugin()
        val mockContext = Mockito.mock(Context::class.java)
        Mockito.`when`(mockContext.filesDir).thenReturn(tempDir)
        plugin.applicationContext = mockContext
        plugin.sdkIntProvider = { 24 }
        plugin.mainThreadPoster = { it.run() }

        val dispatcher = RecordingDispatcher()
        plugin.foregroundServiceDispatcher = dispatcher

        // Configure maxConcurrentTasks = 1 so a second task remains queued.
        val configResult = Mockito.mock(MethodChannel.Result::class.java)
        plugin.onMethodCall(
            MethodCall("configure", mapOf("maxConcurrentTasks" to 1, "enableNotifications" to true)),
            configResult
        )

        // Register an active worker occupying the single concurrency slot.
        val savePath1 = File(tempDir, "active.bin").absolutePath
        plugin.registerRunningTaskForTesting("task_active", savePath1) {}

        // Enqueue a second task which must stay queued while slot 1 is occupied.
        val enqueueResult = Mockito.mock(MethodChannel.Result::class.java)
        plugin.onMethodCall(
            MethodCall(
                "enqueue",
                mapOf(
                    "taskId" to "task_queued",
                    "url" to "https://example.invalid/queued.bin",
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "queued.bin",
                    "maxRetries" to 0
                )
            ),
            enqueueResult
        )

        val startsBeforeDetach = dispatcher.events.count { it.startsWith("start:") }

        // Detach from FlutterEngine.
        val mockBinding = Mockito.mock(FlutterPlugin.FlutterPluginBinding::class.java)
        plugin.onDetachedFromEngine(mockBinding)

        // Simulate an exiting worker invoking scheduleQueue() after detach.
        plugin.scheduleQueue()

        val startsAfterDetach = dispatcher.events.count { it.startsWith("start:") }
        assertEquals(startsBeforeDetach, startsAfterDetach, "Must not start FGS after detach")
        assertFalse(XueHuaDownloadForegroundService.isRequestedForTesting())

        // Verify queued task was NOT respawned into running.
        var queuedStatus: String? = null
        plugin.onMethodCall(
            MethodCall("getTask", mapOf("taskId" to "task_queued")),
            object : MethodChannel.Result {
                override fun success(result: Any?) {
                    queuedStatus = (result as? Map<*, *>)?.get("status") as? String
                }
                override fun error(errorCode: String, errorMessage: String?, errorDetails: Any?) {}
                override fun notImplemented() {}
            }
        )
        assertEquals("queued", queuedStatus)
    }

    /**
     * 验证 3 线程分片下载发出多条 Range 206 请求、最终 SHA-256 一致且清理临时文件。
     *
     * Verifies 3-thread multipart download issues multiple Range 206 requests, matches SHA-256,
     * and removes `.part` and `.part.meta` upon completion.
     */
    @Test
    fun multipartDownload_threeThreads_splitsRangeAndMatchesSha256() {
        val payload = deterministicBytes(128 * 1024, seed = 11)
        val expectedSha = sha256Hex(payload)
        val range206Count = AtomicInteger(0)

        val server = startLocalServer { exchange ->
            serveBytesWithRange(
                req = exchange,
                payload = payload,
                etag = "\"mp-v1\"",
                supportRange = true,
                range206Counter = range206Count
            )
        }
        val plugin = createConfiguredTestPlugin()
        try {
            val url = "http://127.0.0.1:${server.address.port}/three_threads.bin"
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "mp_3threads",
                    "url" to url,
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "three_threads.bin",
                    "maxRetries" to 1,
                    "multipartConfig" to mapOf(
                        "enabled" to true,
                        "threadsPerTask" to 3,
                        "minFileSizeBytes" to 1024,
                        "minChunkSizeBytes" to 1024
                    )
                )
            )

            val done = waitForTerminalTask(plugin, "mp_3threads")
            assertEquals("completed", done["status"], "Expected completed, got $done")
            assertEquals(true, done["isMultipart"])
            assertEquals(3, (done["chunkCount"] as Number).toInt())
            assertTrue(
                range206Count.get() >= 3,
                "Expected >= 3 Range 206 requests, got ${range206Count.get()}"
            )

            val targetFile = File(tempDir, "three_threads.bin")
            assertTrue(targetFile.exists(), "Final target file must exist")
            assertEquals(expectedSha, sha256Hex(targetFile.readBytes()))
            assertFalse(File("${targetFile.absolutePath}.part").exists(), ".part should be deleted")
            assertFalse(File("${targetFile.absolutePath}.part.meta").exists(), ".part.meta should be deleted")
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    /**
     * 验证服务端忽略 Range 返回 200 OK 时自动降级单流下载且 SHA-256 一致。
     *
     * Verifies automatic fallback to single-stream download when the server ignores Range and returns 200 OK.
     */
    @Test
    fun multipartDownload_serverIgnoresRange_fallsBackToSingleStream() {
        val payload = deterministicBytes(64 * 1024, seed = 23)
        val expectedSha = sha256Hex(payload)

        val server = startLocalServer { exchange ->
            serveBytesWithRange(
                req = exchange,
                payload = payload,
                etag = "\"no-range-v1\"",
                supportRange = false
            )
        }
        val plugin = createConfiguredTestPlugin()
        try {
            val url = "http://127.0.0.1:${server.address.port}/fallback.bin"
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "mp_fallback",
                    "url" to url,
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "fallback.bin",
                    "maxRetries" to 0,
                    "multipartConfig" to mapOf(
                        "enabled" to true,
                        "threadsPerTask" to 3,
                        "minFileSizeBytes" to 1024,
                        "minChunkSizeBytes" to 1024,
                        "fallbackToSingleStream" to true
                    )
                )
            )

            val done = waitForTerminalTask(plugin, "mp_fallback")
            assertEquals("completed", done["status"], "Expected completed, got $done")
            val targetFile = File(tempDir, "fallback.bin")
            assertTrue(targetFile.exists())
            assertEquals(expectedSha, sha256Hex(targetFile.readBytes()))
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    /**
     * 验证禁用单流降级且服务端不支持 Range 时失败并返回 multipart_not_supported 错误码。
     *
     * Verifies failure with `multipart_not_supported` when `fallbackToSingleStream = false` and server returns 200.
     */
    @Test
    fun multipartDownload_fallbackDisabledAndNoRange_failsWithMultipartNotSupported() {
        val payload = deterministicBytes(32 * 1024, seed = 31)

        val server = startLocalServer { exchange ->
            serveBytesWithRange(
                req = exchange,
                payload = payload,
                etag = "\"no-range-strict\"",
                supportRange = false
            )
        }
        val plugin = createConfiguredTestPlugin()
        try {
            val url = "http://127.0.0.1:${server.address.port}/strict.bin"
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "mp_strict",
                    "url" to url,
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "strict.bin",
                    "maxRetries" to 0,
                    "multipartConfig" to mapOf(
                        "enabled" to true,
                        "threadsPerTask" to 3,
                        "minFileSizeBytes" to 1024,
                        "minChunkSizeBytes" to 1024,
                        "fallbackToSingleStream" to false
                    )
                )
            )

            val done = waitForTerminalTask(plugin, "mp_strict")
            assertEquals("failed", done["status"], "Expected failed, got $done")
            val errorMap = done["error"] as? Map<*, *>
            assertNotNull(errorMap, "Expected structured error map")
            assertEquals("multipart_not_supported", errorMap["code"])
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    /**
     * 验证分片下载中途暂停会持久化 .part.meta 断点，恢复后完整落盘且 SHA-256 一致。
     *
     * Verifies mid-download pause persists `.part.meta` with partial bytes and resume completes with matching SHA-256.
     */
    @Test
    fun multipartDownload_pauseAndResume_persistsSidecarAndMatchesSha256() {
        val payload = deterministicBytes(128 * 1024, seed = 41)
        val expectedSha = sha256Hex(payload)
        val throttled = AtomicBoolean(true)

        val server = startLocalServer { exchange ->
            serveBytesWithRange(
                req = exchange,
                payload = payload,
                etag = "\"pause-v1\"",
                supportRange = true,
                throttleFlag = throttled
            )
        }
        val plugin = createConfiguredTestPlugin()
        try {
            val url = "http://127.0.0.1:${server.address.port}/pause_resume.bin"
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "mp_pause",
                    "url" to url,
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "pause_resume.bin",
                    "maxRetries" to 1,
                    "multipartConfig" to mapOf(
                        "enabled" to true,
                        "threadsPerTask" to 3,
                        "minFileSizeBytes" to 1024,
                        "minChunkSizeBytes" to 1024
                    )
                )
            )

            waitUntilDownloadedBytes(plugin, "mp_pause", minBytes = 4096L)
            val paused = invokeMethod(plugin, "pause", mapOf("taskId" to "mp_pause")) as? Map<*, *>
            assertNotNull(paused)
            assertEquals("paused", paused["status"])
            val downloadedAtPause = (paused["downloadedBytes"] as Number).toLong()
            val totalAtPause = (paused["totalBytes"] as Number).toLong()
            assertTrue(
                downloadedAtPause in 1L until totalAtPause,
                "Expected 0 < downloadedBytes < totalBytes, got $downloadedAtPause / $totalAtPause"
            )

            val targetFile = File(tempDir, "pause_resume.bin")
            assertTrue(
                File("${targetFile.absolutePath}.part.meta").exists(),
                "Expected .part.meta sidecar to exist while paused"
            )

            throttled.set(false)
            val resumed = invokeMethod(plugin, "resume", mapOf("taskId" to "mp_pause")) as? Map<*, *>
            assertNotNull(resumed)

            val done = waitForTerminalTask(plugin, "mp_pause")
            assertEquals("completed", done["status"], "Expected completed after resume, got $done")
            assertEquals(expectedSha, sha256Hex(targetFile.readBytes()))
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    /**
     * 验证暂停期间远端 ETag 与内容变更时，恢复后自动重置并下载到最新内容。
     *
     * Verifies resume resets and downloads the updated payload when remote ETag and content change while paused.
     */
    @Test
    fun multipartDownload_remoteEtagChangedWhilePaused_resetsAndDownloadsNewContent() {
        val payloadV1 = deterministicBytes(128 * 1024, seed = 51)
        val payloadV2 = deterministicBytes(128 * 1024, seed = 99)
        val expectedShaV2 = sha256Hex(payloadV2)
        val activePayload = AtomicReference(payloadV1)
        val activeEtag = AtomicReference("\"etag-v1\"")
        val throttled = AtomicBoolean(true)

        val server = startLocalServer { exchange ->
            serveBytesWithRange(
                req = exchange,
                payload = activePayload.get(),
                etag = activeEtag.get(),
                supportRange = true,
                throttleFlag = throttled
            )
        }
        val plugin = createConfiguredTestPlugin()
        try {
            val url = "http://127.0.0.1:${server.address.port}/etag_change.bin"
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "mp_etag",
                    "url" to url,
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "etag_change.bin",
                    "maxRetries" to 2,
                    "multipartConfig" to mapOf(
                        "enabled" to true,
                        "threadsPerTask" to 3,
                        "minFileSizeBytes" to 1024,
                        "minChunkSizeBytes" to 1024,
                        "validateRangeConsistency" to true
                    )
                )
            )

            waitUntilDownloadedBytes(plugin, "mp_etag", minBytes = 4096L)
            val paused = invokeMethod(plugin, "pause", mapOf("taskId" to "mp_etag")) as? Map<*, *>
            assertNotNull(paused)
            assertEquals("paused", paused["status"])

            activePayload.set(payloadV2)
            activeEtag.set("\"etag-v2\"")
            throttled.set(false)

            invokeMethod(plugin, "resume", mapOf("taskId" to "mp_etag"))
            val done = waitForTerminalTask(plugin, "mp_etag")
            assertEquals("completed", done["status"], "Expected completed with new ETag payload, got $done")

            val targetFile = File(tempDir, "etag_change.bin")
            assertTrue(targetFile.exists())
            assertEquals(expectedShaV2, sha256Hex(targetFile.readBytes()))
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    /**
     * 验证小于阈值的文件以及 POST 请求自动跳过分片并单流成功完成。
     *
     * Verifies files below `minFileSizeBytes` and HTTP `POST` requests bypass multipart and complete via single stream.
     */
    @Test
    fun multipartDownload_smallFileAndPost_skipsMultipartAndCompletes() {
        val smallPayload = deterministicBytes(512, seed = 61)
        val postPayload = deterministicBytes(16 * 1024, seed = 67)

        val server = startLocalServer { req ->
            val path = req.path
            if (path == "/small.bin") {
                serveBytesWithRange(
                    req = req,
                    payload = smallPayload,
                    etag = "\"small-v1\"",
                    supportRange = true
                )
            } else {
                req.sendResponse(
                    statusCode = 200,
                    statusText = "OK",
                    headers = mapOf("Content-Type" to "application/octet-stream"),
                    contentLength = postPayload.size.toLong()
                ) { out ->
                    out.write(postPayload)
                    out.flush()
                }
            }
        }
        val plugin = createConfiguredTestPlugin()
        try {
            val baseUrl = "http://127.0.0.1:${server.address.port}"
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "mp_small",
                    "url" to "$baseUrl/small.bin",
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "small.bin",
                    "maxRetries" to 0,
                    "multipartConfig" to mapOf(
                        "enabled" to true,
                        "threadsPerTask" to 3,
                        "minFileSizeBytes" to 4096,
                        "minChunkSizeBytes" to 1024
                    )
                )
            )
            val smallDone = waitForTerminalTask(plugin, "mp_small")
            assertEquals("completed", smallDone["status"])
            assertEquals(false, smallDone["isMultipart"])
            assertEquals(sha256Hex(smallPayload), sha256Hex(File(tempDir, "small.bin").readBytes()))

            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "mp_post",
                    "url" to "$baseUrl/post.bin",
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "post.bin",
                    "method" to "POST",
                    "postBody" to "{\"test\":true}",
                    "maxRetries" to 0,
                    "multipartConfig" to mapOf(
                        "enabled" to true,
                        "threadsPerTask" to 3,
                        "minFileSizeBytes" to 1024,
                        "minChunkSizeBytes" to 1024
                    )
                )
            )
            val postDone = waitForTerminalTask(plugin, "mp_post")
            assertEquals("completed", postDone["status"])
            assertEquals(false, postDone["isMultipart"])
            assertEquals(sha256Hex(postPayload), sha256Hex(File(tempDir, "post.bin").readBytes()))
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    /**
     * 验证限速下载中 cancel(deletePartialFile = true) 后立即 retry 不会导致旧线程误删新线程文件。
     *
     * Verifies `cancel(deletePartialFile = true)` followed immediately by `retry` completes cleanly
     * without the exiting worker deleting the new worker's partial or final files.
     */
    @Test
    fun cancelWithDeleteThenImmediateRetry_doesNotDeleteNewWorkerFiles() {
        val payload = deterministicBytes(128 * 1024, seed = 73)
        val expectedSha = sha256Hex(payload)
        val throttled = AtomicBoolean(true)

        val server = startLocalServer { exchange ->
            serveBytesWithRange(
                req = exchange,
                payload = payload,
                etag = "\"race-retry-v1\"",
                supportRange = true,
                throttleFlag = throttled
            )
        }
        val plugin = createConfiguredTestPlugin()
        try {
            val url = "http://127.0.0.1:${server.address.port}/cancel_retry.bin"
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "mp_cancel_retry",
                    "url" to url,
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "cancel_retry.bin",
                    "maxRetries" to 1,
                    "multipartConfig" to mapOf(
                        "enabled" to true,
                        "threadsPerTask" to 3,
                        "minFileSizeBytes" to 1024,
                        "minChunkSizeBytes" to 1024
                    )
                )
            )

            waitUntilDownloadedBytes(plugin, "mp_cancel_retry", minBytes = 4096L)
            invokeMethod(
                plugin,
                "cancel",
                mapOf("taskId" to "mp_cancel_retry", "deletePartialFile" to true)
            )
            throttled.set(false)
            val retried = invokeMethod(plugin, "retry", mapOf("taskId" to "mp_cancel_retry")) as? Map<*, *>
            assertNotNull(retried)

            val done = waitForTerminalTask(plugin, "mp_cancel_retry")
            assertEquals("completed", done["status"], "Expected completed after cancel+retry, got $done")

            val targetFile = File(tempDir, "cancel_retry.bin")
            assertTrue(targetFile.exists(), "Final target file must exist after retry")
            assertEquals(expectedSha, sha256Hex(targetFile.readBytes()))
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    /**
     * 创建已关闭通知与磁盘空间预检的 JVM 测试用插件实例。
     *
     * Creates a JVM test plugin instance with notifications and disk space pre-checks disabled.
     *
     * @return 初始化完成的插件实例 / Configured plugin instance for JVM unit tests.
     */
    private fun createConfiguredTestPlugin(): XueHuaNaviteBackgroundDownloaderPlugin {
        val plugin = XueHuaNaviteBackgroundDownloaderPlugin()
        val mockContext = Mockito.mock(Context::class.java)
        Mockito.`when`(mockContext.filesDir).thenReturn(tempDir)
        plugin.applicationContext = mockContext
        plugin.sdkIntProvider = { 24 }
        plugin.mainThreadPoster = { it.run() }
        plugin.foregroundServiceDispatcher = RecordingDispatcher()
        invokeMethod(
            plugin,
            "configure",
            mapOf(
                "maxConcurrentTasks" to 2,
                "enableNotifications" to false,
                "checkDiskSpace" to false,
                "progressUpdateIntervalMs" to 50
            )
        )
        return plugin
    }

    /**
     * 同步调用插件 MethodChannel 方法并等待异步 Result 完成。
     *
     * Synchronously invokes a plugin method call and awaits its [MethodChannel.Result].
     *
     * @param plugin 目标插件实例 / Target plugin instance.
     * @param method 方法名称 / Method name.
     * @param args 可选参数映射 / Optional arguments map.
     * @return 方法成功返回值 / Result value returned via `success`.
     */
    private fun invokeMethod(
        plugin: XueHuaNaviteBackgroundDownloaderPlugin,
        method: String,
        args: Any? = null
    ): Any? {
        val latch = CountDownLatch(1)
        val valueRef = AtomicReference<Any?>()
        val errorRef = AtomicReference<String?>()
        plugin.onMethodCall(
            MethodCall(method, args),
            object : MethodChannel.Result {
                override fun success(result: Any?) {
                    valueRef.set(result)
                    latch.countDown()
                }

                override fun error(errorCode: String, errorMessage: String?, errorDetails: Any?) {
                    errorRef.set("$errorCode: $errorMessage")
                    latch.countDown()
                }

                override fun notImplemented() {
                    errorRef.set("notImplemented: $method")
                    latch.countDown()
                }
            }
        )
        assertTrue(latch.await(15, TimeUnit.SECONDS), "Timed out waiting for method '$method'")
        assertEquals(null, errorRef.get(), "Unexpected error for method '$method': ${errorRef.get()}")
        return valueRef.get()
    }

    /**
     * 轮询等待任务达到终态（completed / failed / canceled）。
     *
     * Polls `getTask` until the task reaches a terminal state (`completed`, `failed`, or `canceled`).
     *
     * @param plugin 目标插件实例 / Target plugin instance.
     * @param taskId 任务唯一标识符 / Unique task identifier.
     * @param timeoutMs 最大等待毫秒数 / Maximum wait duration in milliseconds.
     * @return 终态任务快照映射 / Terminal task snapshot map.
     */
    private fun waitForTerminalTask(
        plugin: XueHuaNaviteBackgroundDownloaderPlugin,
        taskId: String,
        timeoutMs: Long = 20_000L
    ): Map<*, *> {
        val deadline = System.currentTimeMillis() + timeoutMs
        var latest: Map<*, *>? = null
        while (System.currentTimeMillis() < deadline) {
            latest = invokeMethod(plugin, "getTask", mapOf("taskId" to taskId)) as? Map<*, *>
            val status = latest?.get("status") as? String
            if (status == "completed" || status == "failed" || status == "canceled") {
                return latest
            }
            Thread.sleep(50L)
        }
        throw AssertionError("Task $taskId did not reach terminal state in ${timeoutMs}ms; last=$latest")
    }

    /**
     * 轮询等待任务至少写入指定字节数。
     *
     * Polls `getTask` until the task has downloaded at least [minBytes] bytes.
     *
     * @param plugin 目标插件实例 / Target plugin instance.
     * @param taskId 任务唯一标识符 / Unique task identifier.
     * @param minBytes 期望最小已下载字节数 / Minimum downloaded byte threshold.
     * @param timeoutMs 最大等待毫秒数 / Maximum wait duration in milliseconds.
     */
    private fun waitUntilDownloadedBytes(
        plugin: XueHuaNaviteBackgroundDownloaderPlugin,
        taskId: String,
        minBytes: Long,
        timeoutMs: Long = 15_000L
    ) {
        val deadline = System.currentTimeMillis() + timeoutMs
        while (System.currentTimeMillis() < deadline) {
            val current = invokeMethod(plugin, "getTask", mapOf("taskId" to taskId)) as? Map<*, *>
            val bytes = (current?.get("downloadedBytes") as? Number)?.toLong() ?: 0L
            val status = current?.get("status") as? String
            if (bytes >= minBytes || status == "completed" || status == "failed") {
                return
            }
            Thread.sleep(30L)
        }
        throw AssertionError("Task $taskId did not download $minBytes bytes in ${timeoutMs}ms")
    }



    /**
     * 在 127.0.0.1 随机端口启动带多线程执行器的本地 HTTP 测试服务器。
     *
     * Starts a local loopback HTTP/1.1 test server on an ephemeral port backed by a thread pool.
     *
     * @param handler HTTP 请求处理回调 / Request handler lambda.
     * @return 已启动的本地测试服务器实例 / Started [LocalTestHttpServer] instance.
     */
    private fun startLocalServer(handler: (LocalHttpRequest) -> Unit): LocalTestHttpServer {
        val serverSocket = ServerSocket(0, 64, InetAddress.getByName("127.0.0.1"))
        val executor = Executors.newCachedThreadPool()
        val server = LocalTestHttpServer(serverSocket, executor)
        executor.execute {
            while (server.isRunning()) {
                val socket: Socket = try {
                    serverSocket.accept()
                } catch (_: Throwable) {
                    break
                }
                executor.execute {
                    socket.use { s ->
                        try {
                            s.soTimeout = 10_000
                            val input = BufferedInputStream(s.getInputStream())
                            val output = BufferedOutputStream(s.getOutputStream())
                            val requestLine = readHttpLine(input) ?: return@execute
                            val tokens = requestLine.split(" ")
                            if (tokens.size < 2) return@execute
                            val method = tokens[0].uppercase()
                            val path = tokens[1]
                            val headers = mutableMapOf<String, String>()
                            var contentLength = 0
                            while (true) {
                                val line = readHttpLine(input) ?: break
                                if (line.isEmpty()) break
                                val colon = line.indexOf(':')
                                if (colon > 0) {
                                    val k = line.substring(0, colon).trim().lowercase()
                                    val v = line.substring(colon + 1).trim()
                                    headers[k] = v
                                    if (k == "content-length") {
                                        contentLength = v.toIntOrNull() ?: 0
                                    }
                                }
                            }
                            if (contentLength > 0) {
                                val discard = ByteArray(contentLength)
                                var readTotal = 0
                                while (readTotal < contentLength) {
                                    val n = input.read(discard, readTotal, contentLength - readTotal)
                                    if (n <= 0) break
                                    readTotal += n
                                }
                            }
                            handler(LocalHttpRequest(method, path, headers, output))
                        } catch (_: Throwable) {
                            // 客户端主动断开连接或服务关闭 / Client disconnected or server stopped.
                        }
                    }
                }
            }
        }
        return server
    }

    /**
     * 从输入流读取一行以 CRLF 或 LF 结尾的 HTTP 文本行。
     *
     * Reads a single CRLF- or LF-terminated HTTP header line from [input].
     */
    private fun readHttpLine(input: BufferedInputStream): String? {
        val sb = StringBuilder()
        var sawAny = false
        while (true) {
            val b = input.read()
            if (b == -1) {
                return if (sawAny) sb.toString() else null
            }
            sawAny = true
            if (b == '\n'.code) {
                if (sb.isNotEmpty() && sb[sb.length - 1] == '\r') {
                    sb.deleteCharAt(sb.length - 1)
                }
                return sb.toString()
            }
            sb.append(b.toChar())
        }
    }

    /**
     * 统一释放插件与本地测试 HTTP 服务器资源。
     *
     * Detaches the plugin and stops the local [LocalTestHttpServer].
     *
     * @param plugin 插件实例 / Plugin instance to detach.
     * @param server 本地 HTTP 测试服务器实例 / Local [LocalTestHttpServer] to stop.
     */
    private fun shutdownTestResources(
        plugin: XueHuaNaviteBackgroundDownloaderPlugin,
        server: LocalTestHttpServer
    ) {
        runCatching {
            val binding = Mockito.mock(FlutterPlugin.FlutterPluginBinding::class.java)
            plugin.onDetachedFromEngine(binding)
        }
        runCatching { server.stop() }
    }

    /**
     * 处理支持或忽略 HTTP Range、If-Range 与可选限速分块写出的测试响应。
     *
     * Serves deterministic byte payloads with optional Range/If-Range support and chunked throttling.
     *
     * @param req HTTP 请求上下文 / Active [LocalHttpRequest].
     * @param payload 源字节数组 / Source payload bytes.
     * @param etag 响应 ETag 值 / Response `ETag` header value.
     * @param supportRange 是否支持 206 Partial Content / Whether to honor `Range` headers.
     * @param range206Counter 可选 206 请求计数器 / Optional counter incremented for every 206 response.
     * @param throttleFlag 可选限速开关 / Optional atomic flag enabling chunked sleep throttling.
     */
    private fun serveBytesWithRange(
        req: LocalHttpRequest,
        payload: ByteArray,
        etag: String,
        supportRange: Boolean,
        range206Counter: AtomicInteger? = null,
        throttleFlag: AtomicBoolean? = null
    ) {
        val rangeHeader = req.headers["range"]
        val ifRangeHeader = req.headers["if-range"]

        val respHeaders = linkedMapOf(
            "Content-Type" to "application/octet-stream",
            "ETag" to etag
        )
        if (supportRange) {
            respHeaders["Accept-Ranges"] = "bytes"
        }

        if (req.method == "HEAD") {
            req.sendResponse(200, "OK", respHeaders, payload.size.toLong())
            return
        }

        val ifRangeMismatch = !ifRangeHeader.isNullOrBlank() && ifRangeHeader.trim() != etag
        if (supportRange && !ifRangeMismatch && rangeHeader != null && rangeHeader.startsWith("bytes=")) {
            val parts = rangeHeader.removePrefix("bytes=").split("-")
            val start = parts[0].toInt()
            val end = if (parts.size > 1 && parts[1].isNotEmpty()) {
                minOf(parts[1].toInt(), payload.size - 1)
            } else {
                payload.size - 1
            }
            val length = end - start + 1
            range206Counter?.incrementAndGet()
            respHeaders["Content-Range"] = "bytes $start-$end/${payload.size}"
            req.sendResponse(206, "Partial Content", respHeaders, length.toLong()) { out ->
                writePossiblyThrottled(out, payload, start, length, throttleFlag)
            }
        } else {
            req.sendResponse(200, "OK", respHeaders, payload.size.toLong()) { out ->
                writePossiblyThrottled(out, payload, 0, payload.size, throttleFlag)
            }
        }
    }

    /**
     * 按块写出响应体，并在限速开启且响应大于 1 字节时短暂休眠以便触发中途暂停/取消。
     *
     * Writes response bytes in small chunks with optional sleep throttling for pause/cancel tests.
     *
     * @param out 响应体输出流 / Response body [OutputStream].
     * @param payload 源字节数组 / Source byte array.
     * @param offset 起始偏移 / Starting offset in [payload].
     * @param length 写出字节数 / Number of bytes to write.
     * @param throttleFlag 可选限速开关 / Optional throttling toggle.
     */
    private fun writePossiblyThrottled(
        out: OutputStream,
        payload: ByteArray,
        offset: Int,
        length: Int,
        throttleFlag: AtomicBoolean?
    ) {
        if (throttleFlag == null || length <= 1) {
            out.write(payload, offset, length)
            out.flush()
            return
        }
        var pos = offset
        val endExclusive = offset + length
        val step = 2048
        while (pos < endExclusive) {
            val count = minOf(step, endExclusive - pos)
            out.write(payload, pos, count)
            out.flush()
            pos += count
            if (throttleFlag.get()) {
                Thread.sleep(25L)
            }
        }
    }

    /**
     * 生成确定性测试字节数组。
     *
     * Generates a deterministic byte array for checksum verification.
     *
     * @param size 字节长度 / Target array size in bytes.
     * @param seed 伪随机种子 / Deterministic seed multiplier.
     * @return 生成的字节数组 / Generated byte array.
     */
    private fun deterministicBytes(size: Int, seed: Int): ByteArray {
        return ByteArray(size) { i -> ((i * seed + 17) and 0xFF).toByte() }
    }

    /**
     * 计算字节数组的小写 SHA-256 十六进制摘要。
     *
     * Computes lowercase hexadecimal SHA-256 digest for [bytes].
     *
     * @param bytes 输入字节数组 / Input bytes.
     * @return 64 位小写十六进制 SHA-256 字符串 / 64-character lowercase hex SHA-256 digest.
     */
    private fun sha256Hex(bytes: ByteArray): String {
        val digest = MessageDigest.getInstance("SHA-256").digest(bytes)
        return digest.joinToString("") { "%02x".format(it) }
    }

    private fun mockStartIntent(): Intent {
        val intent = Mockito.mock(Intent::class.java)
        Mockito.`when`(intent.action).thenReturn(XueHuaDownloadForegroundService.ACTION_START)
        Mockito.`when`(intent.getStringExtra(XueHuaDownloadForegroundService.EXTRA_CHANNEL_ID))
            .thenReturn(XueHuaDownloadForegroundService.DEFAULT_CHANNEL_ID)
        Mockito.`when`(intent.getStringExtra(XueHuaDownloadForegroundService.EXTRA_CHANNEL_NAME))
            .thenReturn(XueHuaDownloadForegroundService.DEFAULT_CHANNEL_NAME)
        Mockito.`when`(intent.getIntExtra(XueHuaDownloadForegroundService.EXTRA_ACTIVE_COUNT, 1))
            .thenReturn(1)
        return intent
    }

    @Test
    fun autoResumeOnStartup_true_resumesStartupInterruptedTasks() {
        val payload = deterministicBytes(48 * 1024, seed = 77)
        val expectedHash = sha256Hex(payload)
        val server = startLocalServer { req ->
            serveBytesWithRange(req, payload, supportRange = true, etag = "\"v-autoresume\"")
        }
        val plugin1 = createConfiguredTestPlugin()
        val saveDir = File(tempDir, "autoresume_dir").apply { mkdirs() }
        val url = "http://127.0.0.1:${server.address.port}/resume.bin"
        try {
            val taskFile = File(tempDir, "xue_hua_downloader_tasks.json")
            val savePath = File(saveDir, "resume.bin").absolutePath
            val persistedJson = """
                {
                  "tasks": [
                    {
                      "taskId": "startup_1",
                      "url": "$url",
                      "saveDirectory": "${saveDir.absolutePath}",
                      "fileName": "resume.bin",
                      "savePath": "$savePath",
                      "status": "running",
                      "group": "default",
                      "priority": "normal",
                      "conflictResolution": "overwrite",
                      "method": "GET",
                      "downloadedBytes": 0,
                      "totalBytes": ${payload.size},
                      "progress": 0.0,
                      "retryCount": 0,
                      "maxRetries": 2,
                      "supportsResume": true,
                      "allowPause": true,
                      "requiresUnmeteredNetwork": false,
                      "checksumAlgorithm": "sha256",
                      "createdAtMs": 1000,
                      "updatedAtMs": 1000,
                      "headers": {},
                      "metadata": {},
                      "notificationConfig": {"enabled": false, "showProgress": false}
                    }
                  ]
                }
            """.trimIndent()
            taskFile.writeText(persistedJson)

            val plugin2 = createConfiguredTestPlugin()
            plugin2.loadPersistedTasks()
            val before = invokeMethod(plugin2, "getTask", mapOf("taskId" to "startup_1")) as Map<*, *>
            assertEquals("paused", before["status"])

            invokeMethod(
                plugin2,
                "configure",
                mapOf(
                    "autoResumeOnStartup" to true,
                    "enableNotifications" to false,
                    "maxConcurrentTasks" to 2,
                    "multipartConfig" to mapOf("enabled" to false)
                )
            )
            val terminal = waitForTerminalTask(plugin2, "startup_1", timeoutMs = 15_000L)
            assertEquals("completed", terminal["status"])
            assertEquals(expectedHash, sha256Hex(File(savePath).readBytes()))
            shutdownTestResources(plugin2, server)
        } finally {
            shutdownTestResources(plugin1, server)
        }
    }

    @Test
    fun uniqueName_concurrentEnqueueAll_assignsDistinctPaths() {
        val payload = deterministicBytes(32 * 1024, seed = 88)
        val server = startLocalServer { req ->
            serveBytesWithRange(req, payload, supportRange = true, etag = "\"v-unique\"")
        }
        val plugin = createConfiguredTestPlugin()
        val saveDir = File(tempDir, "unique_dir").apply { mkdirs() }
        val url = "http://127.0.0.1:${server.address.port}/dup.bin"
        try {
            invokeMethod(
                plugin,
                "configure",
                mapOf(
                    "enableNotifications" to false,
                    "maxConcurrentTasks" to 3,
                    "multipartConfig" to mapOf("enabled" to false)
                )
            )
            @Suppress("UNCHECKED_CAST")
            val created = invokeMethod(
                plugin,
                "enqueueAll",
                mapOf(
                    "requests" to listOf(
                        mapOf(
                            "taskId" to "u1",
                            "url" to url,
                            "saveDirectory" to saveDir.absolutePath,
                            "fileName" to "dup.bin",
                            "conflictResolution" to "uniqueName",
                            "notificationConfig" to mapOf("enabled" to false, "showProgress" to false)
                        ),
                        mapOf(
                            "taskId" to "u2",
                            "url" to url,
                            "saveDirectory" to saveDir.absolutePath,
                            "fileName" to "dup.bin",
                            "conflictResolution" to "uniqueName",
                            "notificationConfig" to mapOf("enabled" to false, "showProgress" to false)
                        )
                    )
                )
            ) as List<Map<*, *>>
            assertEquals(2, created.size)
            val path1 = created[0]["savePath"] as String
            val path2 = created[1]["savePath"] as String
            assertTrue(path1 != path2, "Expected distinct paths for concurrent uniqueName tasks")

            val t1 = waitForTerminalTask(plugin, "u1", timeoutMs = 15_000L)
            val t2 = waitForTerminalTask(plugin, "u2", timeoutMs = 15_000L)
            assertEquals("completed", t1["status"])
            assertEquals("completed", t2["status"])
            assertEquals(payload.size.toLong(), File(path1).length())
            assertEquals(payload.size.toLong(), File(path2).length())
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    @Test
    fun sanitizeFileName_parentTraversalAndControlChars_keptInsideSaveDir() {
        val payload = deterministicBytes(8 * 1024, seed = 91)
        val server = startLocalServer { req ->
            serveBytesWithRange(req, payload, supportRange = true, etag = "\"v-safe\"")
        }
        val plugin = createConfiguredTestPlugin()
        val saveDir = File(tempDir, "safe_dir").apply { mkdirs() }
        val url = "http://127.0.0.1:${server.address.port}/file"
        try {
            invokeMethod(
                plugin,
                "configure",
                mapOf("enableNotifications" to false, "multipartConfig" to mapOf("enabled" to false))
            )
            val created = invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "traversal_1",
                    "url" to url,
                    "saveDirectory" to saveDir.absolutePath,
                    "fileName" to "..",
                    "notificationConfig" to mapOf("enabled" to false, "showProgress" to false)
                )
            ) as Map<*, *>
            val savePath = created["savePath"] as String
            val canonicalSave = File(savePath).canonicalPath
            val canonicalDir = saveDir.canonicalPath
            assertTrue(
                canonicalSave.startsWith("$canonicalDir${File.separator}"),
                "Resolved path $canonicalSave must stay inside $canonicalDir"
            )
            val terminal = waitForTerminalTask(plugin, "traversal_1", timeoutMs = 15_000L)
            assertEquals("completed", terminal["status"])
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    @Test
    fun weakETag_notSentInIfRangeHeader() {
        val payload = deterministicBytes(240 * 1024, seed = 99)
        val seenIfRange = CopyOnWriteArrayList<String>()
        val server = startLocalServer { req ->
            req.headers["if-range"]?.let { seenIfRange.add(it) }
            serveBytesWithRange(req, payload, supportRange = true, etag = "W/\"weak-etag-1\"")
        }
        val plugin = createConfiguredTestPlugin()
        val saveDir = File(tempDir, "weak_etag_dir").apply { mkdirs() }
        val url = "http://127.0.0.1:${server.address.port}/weak.bin"
        try {
            invokeMethod(
                plugin,
                "configure",
                mapOf(
                    "enableNotifications" to false,
                    "multipartConfig" to mapOf(
                        "enabled" to true,
                        "threadsPerTask" to 3,
                        "minFileSizeBytes" to 64 * 1024,
                        "minChunkSizeBytes" to 32 * 1024
                    )
                )
            )
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "weak_1",
                    "url" to url,
                    "saveDirectory" to saveDir.absolutePath,
                    "fileName" to "weak.bin",
                    "notificationConfig" to mapOf("enabled" to false, "showProgress" to false)
                )
            )
            val terminal = waitForTerminalTask(plugin, "weak_1", timeoutMs = 15_000L)
            assertEquals("completed", terminal["status"])
            assertTrue(
                seenIfRange.none { it.startsWith("W/", ignoreCase = true) },
                "Weak ETag must never be sent in If-Range: $seenIfRange"
            )
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    @Test
    fun conflictResolution_fail_failsWithFileExistsWithoutOverwriting() {
        val payload = deterministicBytes(4 * 1024, seed = 101)
        val server = startLocalServer { req ->
            serveBytesWithRange(req, payload, supportRange = true, etag = "\"v-fail\"")
        }
        val plugin = createConfiguredTestPlugin()
        val saveDir = File(tempDir, "fail_conflict_dir").apply { mkdirs() }
        val existingFile = File(saveDir, "existing.bin").apply { writeText("original-content") }
        try {
            val url = "http://127.0.0.1:${server.address.port}/existing.bin"
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "conflict_fail_1",
                    "url" to url,
                    "saveDirectory" to saveDir.absolutePath,
                    "fileName" to "existing.bin",
                    "conflictResolution" to "fail",
                    "maxRetries" to 0
                )
            )
            val done = waitForTerminalTask(plugin, "conflict_fail_1")
            assertEquals("failed", done["status"])
            val err = done["error"] as? Map<*, *>
            assertNotNull(err)
            assertEquals("file_exists", err["code"])
            assertEquals("original-content", existingFile.readText())
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    @Test
    fun multipartProbeStrategy_headOnlyAndHeadFirst_followWireProtocol() {
        val payload = deterministicBytes(64 * 1024, seed = 103)
        val expectedSha = sha256Hex(payload)
        val headCount = AtomicInteger(0)
        val rangeProbeCount = AtomicInteger(0)
        val rejectHeadWith405 = AtomicBoolean(false)

        val server = startLocalServer { req ->
            if (req.method == "HEAD") {
                headCount.incrementAndGet()
                if (rejectHeadWith405.get()) {
                    req.sendResponse(405, "Method Not Allowed", emptyMap(), 0L)
                    return@startLocalServer
                }
            }
            if (req.headers["range"] == "bytes=0-0") {
                rangeProbeCount.incrementAndGet()
            }
            serveBytesWithRange(req, payload, supportRange = true, etag = "\"probe-v1\"")
        }
        val plugin = createConfiguredTestPlugin()
        try {
            val url = "http://127.0.0.1:${server.address.port}/probe.bin"
            // 1. headOnly uses HEAD without Range bytes=0-0 probe
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "probe_head_only",
                    "url" to url,
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "probe_head_only.bin",
                    "maxRetries" to 0,
                    "multipartConfig" to mapOf(
                        "enabled" to true,
                        "threadsPerTask" to 3,
                        "minFileSizeBytes" to 1024,
                        "minChunkSizeBytes" to 1024,
                        "probeStrategy" to "headOnly",
                        "fallbackToSingleStream" to false
                    )
                )
            )
            val done1 = waitForTerminalTask(plugin, "probe_head_only")
            assertEquals("completed", done1["status"])
            assertEquals(true, done1["isMultipart"])
            assertTrue(headCount.get() >= 1, "headOnly should issue HEAD request")
            assertEquals(0, rangeProbeCount.get(), "headOnly should not issue Range 0-0 probe")
            assertEquals(expectedSha, sha256Hex(File(tempDir, "probe_head_only.bin").readBytes()))

            // 2. headFirst falls back to Range 0-0 when HEAD returns 405 even if fallbackToSingleStream == false
            rejectHeadWith405.set(true)
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "probe_head_first",
                    "url" to url,
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "probe_head_first.bin",
                    "maxRetries" to 0,
                    "multipartConfig" to mapOf(
                        "enabled" to true,
                        "threadsPerTask" to 3,
                        "minFileSizeBytes" to 1024,
                        "minChunkSizeBytes" to 1024,
                        "probeStrategy" to "headFirst",
                        "fallbackToSingleStream" to false
                    )
                )
            )
            val done2 = waitForTerminalTask(plugin, "probe_head_first")
            assertEquals("completed", done2["status"], "headFirst must fall back to rangeGet on 405, got $done2")
            assertEquals(true, done2["isMultipart"])
            assertTrue(rangeProbeCount.get() >= 1, "headFirst should fall back to Range 0-0 probe")
            assertEquals(expectedSha, sha256Hex(File(tempDir, "probe_head_first.bin").readBytes()))
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    @Test
    fun priorityScheduling_criticalRunsBeforeHigh() {
        val payload = deterministicBytes(8 * 1024, seed = 107)
        val requestOrder = CopyOnWriteArrayList<String>()
        val server = startLocalServer { req ->
            requestOrder.add(req.path)
            serveBytesWithRange(req, payload, supportRange = true, etag = "\"prio-v1\"")
        }
        val plugin = createConfiguredTestPlugin()
        try {
            invokeMethod(
                plugin,
                "configure",
                mapOf(
                    "maxConcurrentTasks" to 1,
                    "enableNotifications" to false,
                    "checkDiskSpace" to false,
                    "multipartConfig" to mapOf("enabled" to false)
                )
            )
            val releaseBlocker = plugin.registerRunningTaskForTesting(
                "blocker",
                File(tempDir, "blocker.bin").absolutePath
            )
            val baseUrl = "http://127.0.0.1:${server.address.port}"
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "task_high",
                    "url" to "$baseUrl/high.bin",
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "high.bin",
                    "priority" to "high"
                )
            )
            Thread.sleep(15L)
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "task_critical",
                    "url" to "$baseUrl/critical.bin",
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "critical.bin",
                    "priority" to "critical"
                )
            )

            releaseBlocker()
            val tCrit = waitForTerminalTask(plugin, "task_critical")
            val tHigh = waitForTerminalTask(plugin, "task_high")
            assertEquals("completed", tCrit["status"])
            assertEquals("completed", tHigh["status"])
            assertEquals(listOf("/critical.bin", "/high.bin"), requestOrder.toList())
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    @Test
    fun notificationTemplate_replacesFileNamePlaceholder() {
        val mockContext = Mockito.mock(Context::class.java)
        val manager = DownloadNotificationManager(
            contextProvider = { mockContext },
            sdkIntProvider = { 24 },
            channelIdProvider = { "ch" },
            channelNameProvider = { "Ch" },
            globalEnabledProvider = { true }
        )
        assertEquals("report.pdf (50%)", manager.formatTemplate("{fileName} ({progress}%)", "report.pdf", 50, "1 KB/s"))
        assertEquals("report.pdf done", manager.formatTemplate("{filename} done", "report.pdf", 100, "0 B/s"))
    }

    @Test
    fun singleStreamResume_invalidContentRange206_resetsAndCompletes() {
        val payload = deterministicBytes(32 * 1024, seed = 109)
        val expectedSha = sha256Hex(payload)
        val servedBad206 = AtomicBoolean(false)

        val server = startLocalServer { req ->
            val rangeHeader = req.headers["range"]
            if (rangeHeader != null && servedBad206.compareAndSet(false, true)) {
                // Intentionally return a mismatched Content-Range start (0 instead of requested offset)
                val headers = mapOf(
                    "Content-Type" to "application/octet-stream",
                    "Content-Range" to "bytes 0-${payload.size - 1}/${payload.size}",
                    "ETag" to "\"v-range-test\""
                )
                req.sendResponse(206, "Partial Content", headers, payload.size.toLong()) { out ->
                    out.write(payload)
                    out.flush()
                }
            } else {
                serveBytesWithRange(req, payload, supportRange = true, etag = "\"v-range-test\"")
            }
        }
        val plugin = createConfiguredTestPlugin()
        try {
            val targetPath = File(tempDir, "bad_206.bin").absolutePath
            // Seed a stale .part file so single-stream attempt sends Range: bytes=4096-
            File("$targetPath.part").writeBytes(ByteArray(4096) { 0x55 })
            invokeMethod(
                plugin,
                "configure",
                mapOf(
                    "enableNotifications" to false,
                    "checkDiskSpace" to false,
                    "multipartConfig" to mapOf("enabled" to false)
                )
            )
            val url = "http://127.0.0.1:${server.address.port}/bad_206.bin"
            // Put task directly into paused->resume or retry flow via enqueue+seed? Enqueue deletes .part, so seed after pause or create persisted paused task
            val taskFile = File(tempDir, "xue_hua_downloader_tasks.json")
            taskFile.writeText(
                """
                {
                  "tasks": [
                    {
                      "taskId": "bad_206_task",
                      "url": "$url",
                      "saveDirectory": "${tempDir.absolutePath}",
                      "fileName": "bad_206.bin",
                      "savePath": "$targetPath",
                      "status": "paused",
                      "group": "default",
                      "priority": "normal",
                      "conflictResolution": "overwrite",
                      "method": "GET",
                      "downloadedBytes": 4096,
                      "totalBytes": ${payload.size},
                      "progress": 0.1,
                      "retryCount": 0,
                      "maxRetries": 2,
                      "supportsResume": true,
                      "allowPause": true,
                      "requiresUnmeteredNetwork": false,
                      "checksumAlgorithm": "sha256",
                      "retryBaseDelayMs": 100,
                      "createdAtMs": 1000,
                      "updatedAtMs": 1000,
                      "headers": {},
                      "metadata": {},
                      "notificationConfig": {"enabled": false, "showProgress": false}
                    }
                  ]
                }
                """.trimIndent()
            )
            plugin.loadPersistedTasks()
            invokeMethod(plugin, "resume", mapOf("taskId" to "bad_206_task"))
            val done = waitForTerminalTask(plugin, "bad_206_task")
            assertEquals("completed", done["status"], "Expected recovery after bad 206, got $done")
            assertTrue(servedBad206.get(), "Test must have exercised bad 206 path")
            assertEquals(expectedSha, sha256Hex(File(targetPath).readBytes()))
        } finally {
            shutdownTestResources(plugin, server)
        }
    }

    @Test
    fun sidecarMetadataStore_concurrentWrites_neverCorruptMetadata() {
        val store = SidecarMetadataStore()
        val savePath = File(tempDir, "concurrent_meta.bin").absolutePath
        val pool = Executors.newFixedThreadPool(8)
        val errors = CopyOnWriteArrayList<Throwable>()
        val latch = CountDownLatch(8)
        try {
            for (t in 0 until 8) {
                pool.execute {
                    try {
                        for (i in 0 until 25) {
                            val meta = SidecarMetadata(
                                version = 1,
                                url = "https://example.invalid/concurrent.bin",
                                totalBytes = 1024L,
                                eTag = "\"v-$t-$i\"",
                                lastModified = null,
                                chunks = listOf(
                                    ChunkRecord(0, 0L, 511L, downloadedBytes = (i * 10L), status = "running"),
                                    ChunkRecord(1, 512L, 1023L, downloadedBytes = (i * 5L), status = "running")
                                )
                            )
                            store.writeSidecarMetadata(savePath, meta)
                            store.readSidecarMetadata(savePath)
                        }
                    } catch (e: Throwable) {
                        errors.add(e)
                    } finally {
                        latch.countDown()
                    }
                }
            }
            assertTrue(latch.await(15, TimeUnit.SECONDS))
            assertTrue(errors.isEmpty(), "Concurrent sidecar writes failed: $errors")
            val finalMeta = store.readSidecarMetadata(savePath)
            assertNotNull(finalMeta)
            assertEquals(1024L, finalMeta.totalBytes)
            assertEquals(2, finalMeta.chunks.size)
        } finally {
            pool.shutdownNow()
        }
    }

    @Test
    fun multipartDownload_rapidCancel_exitsQuicklyWithout10sHang() {
        val payload = deterministicBytes(256 * 1024, seed = 113)
        val throttled = AtomicBoolean(true)
        val server = startLocalServer { req ->
            serveBytesWithRange(
                req = req,
                payload = payload,
                etag = "\"rapid-cancel-v1\"",
                supportRange = true,
                throttleFlag = throttled
            )
        }
        val plugin = createConfiguredTestPlugin()
        try {
            val url = "http://127.0.0.1:${server.address.port}/rapid_cancel.bin"
            invokeMethod(
                plugin,
                "enqueue",
                mapOf(
                    "taskId" to "rapid_cancel_1",
                    "url" to url,
                    "saveDirectory" to tempDir.absolutePath,
                    "fileName" to "rapid_cancel.bin",
                    "maxRetries" to 0,
                    "multipartConfig" to mapOf(
                        "enabled" to true,
                        "threadsPerTask" to 4,
                        "minFileSizeBytes" to 1024,
                        "minChunkSizeBytes" to 1024
                    )
                )
            )
            val startMs = System.currentTimeMillis()
            val canceled = invokeMethod(
                plugin,
                "cancel",
                mapOf("taskId" to "rapid_cancel_1", "deletePartialFile" to true)
            ) as? Map<*, *>
            val elapsedMs = System.currentTimeMillis() - startMs
            assertNotNull(canceled)
            assertEquals("canceled", canceled["status"])
            assertTrue(elapsedMs < 3500L, "Rapid cancel should exit quickly without 10s latch hang, took ${elapsedMs}ms")
        } finally {
            shutdownTestResources(plugin, server)
        }
    }
}
