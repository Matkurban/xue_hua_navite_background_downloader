import CryptoKit
import Darwin
import Flutter
import Foundation
import Network
import UIKit
import UserNotifications

/// iOS 平台原生多任务分片后台下载插件实现。
///
/// Native multi-task parallel multipart background downloader implementation for iOS.
///
/// 核心特性 / Core features:
/// - 按优先级调度的多任务并发队列（支持 `maxConcurrentTasks` 与全局连接上限 `maxTotalConnections`）
/// - 默认开启的 3 线程原生分片下载（`rangeGet` / `headFirst` / `headOnly` 探测、`pwrite` + `pthread_rwlock_t` 并发偏移写入、`.part.meta` 原子持久化）
/// - 非阻塞令牌桶带宽限速（`dataTask.suspend()` + `asyncAfter` 恢复）、磁盘空间预检、文件预分配、`If-Range`/`ETag` 一致性校验
/// - 后台 `utility` 队列流式 MD5 / SHA-256 完整性校验、`UIBackgroundTaskIdentifier` 后台保活与 `UNUserNotificationCenter` 通知
public final class XueHuaNaviteBackgroundDownloaderPlugin: NSObject,
  FlutterPlugin,
  FlutterStreamHandler,
  URLSessionDataDelegate,
  UNUserNotificationCenterDelegate
{
  /// 共享全局单例实例。
  ///
  /// Shared singleton instance of the iOS downloader plugin.
  public static let shared = XueHuaNaviteBackgroundDownloaderPlugin()

  private static let defaultUserAgent = "XueHuaNativeBackgroundDownloader/1.1.0"

  private var methodChannel: FlutterMethodChannel?
  private var eventChannel: FlutterEventChannel?
  private var eventSink: FlutterEventSink?
  private weak var previousNotificationDelegate: UNUserNotificationCenterDelegate?

  private let stateQueue = DispatchQueue(
    label: "com.kurban.xue_hua_navite_background_downloader.state"
  )
  private let checksumQueue = DispatchQueue(
    label: "com.kurban.xue_hua_navite_background_downloader.checksum",
    qos: .utility
  )
  private var urlSession: URLSession!
  private let sessionDelegateQueue: OperationQueue = {
    let q = OperationQueue()
    q.name = "com.kurban.xue_hua_navite_background_downloader.session"
    q.maxConcurrentOperationCount = 1
    return q
  }()

  private let pathMonitor = NWPathMonitor()
  private var isNetworkAvailable: Bool = true
  private var isNetworkExpensive: Bool = false

  private var backgroundTaskId: UIBackgroundTaskIdentifier = .invalid

  // 全局配置 / Global configuration
  private var maxConcurrentTasks: Int = 3
  private var connectTimeoutMs: Int = 15000
  private var readTimeoutMs: Int = 30000
  private var progressUpdateIntervalMs: Int64 = 250
  private var enableNotifications: Bool = true
  private var userAgent: String = XueHuaNaviteBackgroundDownloaderPlugin.defaultUserAgent
  private var defaultHeaders: [String: String] = [:]
  private var autoResumeOnStartup: Bool = false
  private var multipartConfig: MultipartConfigRecord = MultipartConfigRecord()
  private var maxTotalConnections: Int = 12
  private var maxBytesPerSecond: Int64 = 0
  private var bufferSizeBytes: Int = 64 * 1024
  private var checkDiskSpace: Bool = true
  private var maxRedirects: Int = 10

  // 运行时状态 / Runtime state (guarded by stateQueue)
  private var tasks: [String: TaskRecord] = [:]
  private var activeTaskIds: Set<String> = []
  private var taskGenerations: [String: UInt64] = [:]
  private var canceledDeletePartialTaskIds: Set<String> = []
  private var activeSingleSessions: [Int: ActiveTransfer] = [:]
  private var taskIdToSingleSessionId: [String: Int] = [:]
  private var activeProbes: [Int: ActiveProbeTransfer] = [:]
  private var taskIdToProbeSessionId: [String: Int] = [:]
  private var activeMultipartContexts: [String: MultipartSessionContext] = [:]
  private var chunkSessionToContext: [Int: ActiveChunkTransfer] = [:]
  private var redirectCounts: [Int: Int] = [:]

  // 全局连接池与限速器 / Global connection permit pool & bandwidth throttle
  private var activeNetworkConnections: Int = 0
  private var pendingConnectionWaiters: [() -> Void] = []
  private let globalThrottle = TokenBucketThrottle(bytesPerSecond: 0)

  /// 初始化插件实例，配置高并发 `URLSession`、网络路径监听并异步加载持久化任务。
  ///
  /// Initializes the plugin, configures `URLSession` (`httpMaximumConnectionsPerHost = 64`),
  /// starts `NWPathMonitor`, and restores persisted tasks.
  public override init() {
    super.init()
    let config = URLSessionConfiguration.default
    config.timeoutIntervalForRequest = 15.0
    config.timeoutIntervalForResource = 3600.0
    config.httpMaximumConnectionsPerHost = 64
    config.waitsForConnectivity = false
    urlSession = URLSession(
      configuration: config,
      delegate: self,
      delegateQueue: sessionDelegateQueue
    )

    pathMonitor.pathUpdateHandler = { [weak self] path in
      guard let self = self else { return }
      let available = (path.status == .satisfied)
      let expensive = path.isExpensive
      self.stateQueue.async {
        self.isNetworkAvailable = available
        self.isNetworkExpensive = expensive
      }
    }
    pathMonitor.start(queue: DispatchQueue.global(qos: .utility))

    stateQueue.async {
      self.loadPersistedTasks()
    }
  }

  /// 向 Flutter 引擎注册方法通道、事件通道及通知代理。
  ///
  /// Registers method/event channels and notification delegate with the Flutter plugin registrar.
  ///
  /// - Parameter registrar: Flutter 插件注册器 / Flutter plugin registrar.
  public static func register(with registrar: FlutterPluginRegistrar) {
    let instance = XueHuaNaviteBackgroundDownloaderPlugin.shared
    let methodChannel = FlutterMethodChannel(
      name: "com.kurban.xue_hua_navite_background_downloader/methods",
      binaryMessenger: registrar.messenger()
    )
    let eventChannel = FlutterEventChannel(
      name: "com.kurban.xue_hua_navite_background_downloader/events",
      binaryMessenger: registrar.messenger()
    )
    instance.methodChannel = methodChannel
    instance.eventChannel = eventChannel
    registrar.addMethodCallDelegate(instance, channel: methodChannel)
    eventChannel.setStreamHandler(instance)

    let center = UNUserNotificationCenter.current()
    if center.delegate !== instance {
      instance.previousNotificationDelegate = center.delegate
      center.delegate = instance
    }
  }

  /// 控制应用在前台时如何展示本插件触发的系统下载通知。
  ///
  /// Determines foreground presentation options for download notifications posted by this plugin.
  ///
  /// - Parameters:
  ///   - center: 系统通知中心 / System notification center.
  ///   - notification: 即将展示的通知 / Incoming notification.
  ///   - completionHandler: 展示选项回调 / Presentation options completion handler.
  public func userNotificationCenter(
    _ center: UNUserNotificationCenter,
    willPresent notification: UNNotification,
    withCompletionHandler completionHandler: @escaping (UNNotificationPresentationOptions) -> Void
  ) {
    if notification.request.identifier.hasPrefix("xue_hua_dl_") {
      completionHandler([.banner, .list, .sound])
    } else if let prev = previousNotificationDelegate,
      prev.responds(
        to: #selector(
          UNUserNotificationCenterDelegate.userNotificationCenter(
            _:willPresent:withCompletionHandler:)))
    {
      prev.userNotificationCenter?(
        center, willPresent: notification, withCompletionHandler: completionHandler)
    } else {
      completionHandler([.banner, .list, .sound])
    }
  }

  // MARK: - FlutterStreamHandler

  /// 开始监听任务状态与进度事件流。
  ///
  /// Starts listening to the task update event stream.
  ///
  /// - Parameters:
  ///   - arguments: 可选流参数 / Optional stream arguments.
  ///   - events: 事件发射回调 / Event sink callback.
  /// - Returns: 始终返回 `nil` / Always returns `nil`.
  public func onListen(
    withArguments arguments: Any?,
    eventSink events: @escaping FlutterEventSink
  ) -> FlutterError? {
    self.eventSink = events
    return nil
  }

  /// 取消任务状态与进度事件流监听。
  ///
  /// Cancels the task update event stream subscription.
  ///
  /// - Parameter arguments: 可选取消参数 / Optional cancellation arguments.
  /// - Returns: 始终返回 `nil` / Always returns `nil`.
  public func onCancel(withArguments arguments: Any?) -> FlutterError? {
    self.eventSink = nil
    return nil
  }

  // MARK: - MethodCall Handler

  /// 处理来自 Flutter 侧的所有方法通道调用。
  ///
  /// Handles all incoming Flutter method channel invocations.
  ///
  /// - Parameters:
  ///   - call: 方法调用描述 / Incoming Flutter method call.
  ///   - result: 异步结果回调 / Async result callback.
  public func handle(_ call: FlutterMethodCall, result: @escaping FlutterResult) {
    switch call.method {
    case "configure":
      let args = call.arguments as? [String: Any] ?? [:]
      stateQueue.async {
        self.maxConcurrentTasks = min(16, max(1, args["maxConcurrentTasks"] as? Int ?? 3))
        self.connectTimeoutMs = max(1000, args["connectTimeoutMs"] as? Int ?? 15000)
        self.readTimeoutMs = max(1000, args["readTimeoutMs"] as? Int ?? 30000)
        self.progressUpdateIntervalMs = max(
          50,
          Int64(args["progressUpdateIntervalMs"] as? Int ?? 250)
        )
        self.enableNotifications = args["enableNotifications"] as? Bool ?? true
        self.userAgent =
          args["userAgent"] as? String ?? Self.defaultUserAgent
        self.autoResumeOnStartup = args["autoResumeOnStartup"] as? Bool ?? false
        if let headers = args["defaultHeaders"] as? [String: Any] {
          var mapped: [String: String] = [:]
          for (k, v) in headers {
            mapped[k] = "\(v)"
          }
          self.defaultHeaders = mapped
        }
        self.multipartConfig = MultipartConfigRecord(from: args["multipartConfig"] as? [String: Any])
        self.maxTotalConnections = min(64, max(1, args["maxTotalConnections"] as? Int ?? 12))
        self.maxBytesPerSecond = max(0, (args["maxBytesPerSecond"] as? NSNumber)?.int64Value ?? 0)
        self.globalThrottle.updateRate(self.maxBytesPerSecond)
        self.bufferSizeBytes = min(
          1_048_576,
          max(8192, args["bufferSizeBytes"] as? Int ?? (64 * 1024))
        )
        self.checkDiskSpace = args["checkDiskSpace"] as? Bool ?? true
        self.maxRedirects = min(30, max(0, args["maxRedirects"] as? Int ?? 10))
        self.drainConnectionWaitersLocked()
        self.scheduleQueueLocked()
        DispatchQueue.main.async { result(nil) }
      }

    case "getCapabilities":
      let defaultDir = Self.defaultDownloadDirectory().path
      result([
        "platform": "ios",
        "nativeEngine": "URLSession + BackgroundTask",
        "supportsBackgroundExecution": true,
        "supportsPauseResume": true,
        "supportsSystemNotifications": true,
        "supportsPersistence": true,
        "supportsChecksumVerification": true,
        "supportsNetworkConstraints": true,
        "defaultDownloadDirectory": defaultDir,
        "taskStorePath": Self.persistenceFileURL().path,
        "supportsMultipartDownload": true,
        "maxThreadsPerTask": 16,
        "supportsBandwidthThrottling": true,
      ])

    case "requestNotificationPermission":
      UNUserNotificationCenter.current().requestAuthorization(
        options: [.alert, .sound, .badge]
      ) { granted, _ in
        DispatchQueue.main.async {
          result(granted)
        }
      }

    case "enqueue":
      guard let args = call.arguments as? [String: Any] else {
        result(
          FlutterError(
            code: "invalid_arguments",
            message: "Expected request map",
            details: nil
          )
        )
        return
      }
      stateQueue.async {
        let record = self.createOrResetTaskLocked(from: args)
        self.scheduleQueueLocked()
        let map = record.toMap()
        DispatchQueue.main.async { result(map) }
      }

    case "enqueueAll":
      let args = call.arguments as? [String: Any]
      let reqList = args?["requests"] as? [[String: Any]] ?? []
      stateQueue.async {
        var created: [[String: Any?]] = []
        for req in reqList {
          let record = self.createOrResetTaskLocked(from: req)
          created.append(record.toMap())
        }
        self.scheduleQueueLocked()
        DispatchQueue.main.async { result(created) }
      }

    case "pause":
      let args = call.arguments as? [String: Any]
      let taskId = args?["taskId"] as? String ?? ""
      stateQueue.async {
        let record = self.pauseLocked(taskId: taskId)
        self.scheduleQueueLocked()
        let map = record?.toMap()
        DispatchQueue.main.async { result(map) }
      }

    case "resume":
      let args = call.arguments as? [String: Any]
      let taskId = args?["taskId"] as? String ?? ""
      stateQueue.async {
        let record = self.resumeLocked(taskId: taskId)
        self.scheduleQueueLocked()
        let map = record?.toMap()
        DispatchQueue.main.async { result(map) }
      }

    case "cancel":
      let args = call.arguments as? [String: Any]
      let taskId = args?["taskId"] as? String ?? ""
      let deletePartial = args?["deletePartialFile"] as? Bool ?? true
      stateQueue.async {
        let record = self.cancelLocked(taskId: taskId, deletePartialFile: deletePartial)
        self.scheduleQueueLocked()
        let map = record?.toMap()
        DispatchQueue.main.async { result(map) }
      }

    case "retry":
      let args = call.arguments as? [String: Any]
      let taskId = args?["taskId"] as? String ?? ""
      stateQueue.async {
        let record = self.retryLocked(taskId: taskId)
        self.scheduleQueueLocked()
        let map = record?.toMap()
        DispatchQueue.main.async { result(map) }
      }

    case "removeTask":
      let args = call.arguments as? [String: Any]
      let taskId = args?["taskId"] as? String ?? ""
      let deleteFile = args?["deleteFile"] as? Bool ?? false
      stateQueue.async {
        let removed = self.removeTaskLocked(taskId: taskId, deleteFile: deleteFile)
        self.scheduleQueueLocked()
        DispatchQueue.main.async { result(removed) }
      }

    case "pauseAll":
      let args = call.arguments as? [String: Any]
      let group = args?["group"] as? String
      stateQueue.async {
        var updated: [[String: Any?]] = []
        for record in self.tasks.values {
          if let g = group, record.group != g { continue }
          if record.status == "queued" || record.status == "running" {
            if let paused = self.pauseLocked(taskId: record.taskId) {
              updated.append(paused.toMap())
            }
          }
        }
        self.scheduleQueueLocked()
        DispatchQueue.main.async { result(updated) }
      }

    case "resumeAll":
      let args = call.arguments as? [String: Any]
      let group = args?["group"] as? String
      stateQueue.async {
        var updated: [[String: Any?]] = []
        for record in self.tasks.values {
          if let g = group, record.group != g { continue }
          if record.status == "paused" {
            if let resumed = self.resumeLocked(taskId: record.taskId) {
              updated.append(resumed.toMap())
            }
          }
        }
        self.scheduleQueueLocked()
        DispatchQueue.main.async { result(updated) }
      }

    case "cancelAll":
      let args = call.arguments as? [String: Any]
      let group = args?["group"] as? String
      let deletePartial = args?["deletePartialFiles"] as? Bool ?? true
      stateQueue.async {
        var updated: [[String: Any?]] = []
        for record in self.tasks.values {
          if let g = group, record.group != g { continue }
          if record.status == "queued" || record.status == "running" || record.status == "paused" {
            if let canceled = self.cancelLocked(
              taskId: record.taskId,
              deletePartialFile: deletePartial
            ) {
              updated.append(canceled.toMap())
            }
          }
        }
        self.scheduleQueueLocked()
        DispatchQueue.main.async { result(updated) }
      }

    case "clearCompleted":
      let args = call.arguments as? [String: Any]
      let group = args?["group"] as? String
      let deleteFiles = args?["deleteFiles"] as? Bool ?? false
      stateQueue.async {
        var removedIds: [String] = []
        for (id, record) in self.tasks {
          if let g = group, record.group != g { continue }
          if record.status == "completed" {
            if deleteFiles {
              try? FileManager.default.removeItem(atPath: record.savePath)
            }
            removedIds.append(id)
          }
        }
        for id in removedIds {
          self.tasks.removeValue(forKey: id)
        }
        if !removedIds.isEmpty {
          self.persistTasksLocked()
        }
        DispatchQueue.main.async { result(removedIds.count) }
      }

    case "getTask":
      let args = call.arguments as? [String: Any]
      let taskId = args?["taskId"] as? String ?? ""
      stateQueue.async {
        let map = self.tasks[taskId]?.toMap()
        DispatchQueue.main.async { result(map) }
      }

    case "getAllTasks":
      let args = call.arguments as? [String: Any]
      let group = args?["group"] as? String
      stateQueue.async {
        let list = self.tasks.values
          .filter { group == nil || $0.group == group }
          .sorted { $0.createdAtMs > $1.createdAtMs }
          .map { $0.toMap() }
        DispatchQueue.main.async { result(list) }
      }

    default:
      result(FlutterMethodNotImplemented)
    }
  }

  // MARK: - Connection Pool

  /// 申请全局并发 HTTP 连接许可，满载时将回调入队等待释放。
  ///
  /// Acquires a global HTTP connection permit or enqueues [action] until a slot frees up.
  ///
  /// - Parameter action: 获得许可后立即执行的闭包 / Closure executed once a permit is granted.
  private func acquireConnectionPermitLocked(_ action: @escaping () -> Void) {
    if activeNetworkConnections < maxTotalConnections {
      activeNetworkConnections += 1
      action()
    } else {
      pendingConnectionWaiters.append(action)
    }
  }

  /// 归还一个全局 HTTP 连接许可并唤醒等待队列。
  ///
  /// Releases one global HTTP connection permit and drains pending waiters.
  private func releaseConnectionPermitLocked() {
    if activeNetworkConnections > 0 {
      activeNetworkConnections -= 1
    }
    drainConnectionWaitersLocked()
  }

  /// 在存在空闲连接许可时按 FIFO 顺序唤醒等待中的请求。
  ///
  /// Dispatches queued connection waiters while permits are available.
  private func drainConnectionWaitersLocked() {
    while activeNetworkConnections < maxTotalConnections && !pendingConnectionWaiters.isEmpty {
      let waiter = pendingConnectionWaiters.removeFirst()
      activeNetworkConnections += 1
      waiter()
    }
  }

  // MARK: - Task Management

  /// 返回当前活跃下载任务总数（按任务数而非分片数统计）。
  ///
  /// Returns the number of currently active download tasks (counted by task, not chunks).
  ///
  /// - Returns: 活跃任务数 / Active task count.
  private func nextGenerationLocked(for taskId: String) -> UInt64 {
    let next = (taskGenerations[taskId] ?? 0) &+ 1
    taskGenerations[taskId] = next
    return next
  }

  private func activeTaskCountLocked() -> Int {
    return activeTaskIds.count
  }

  /// 检查指定任务当前是否处于活跃网络执行状态。
  ///
  /// Checks whether [taskId] is currently active in probe, single-stream, multipart, or checksum execution.
  ///
  /// - Parameter taskId: 任务唯一 ID / Task identifier.
  /// - Returns: 活跃时返回 `true` / `true` if active.
  private func isTaskActiveLocked(_ taskId: String) -> Bool {
    return activeTaskIds.contains(taskId)
  }

  /// 停止指定任务所有在途网络请求（探测、单流或全部分片）并安全关闭文件句柄。
  ///
  /// Stops all in-flight network transfers (probe, single-stream, or multipart chunks) for [taskId].
  ///
  /// - Parameters:
  ///   - taskId: 任务唯一 ID / Task identifier.
  ///   - flushMeta: 是否在关闭前落盘 `.part.meta` / Whether to flush `.part.meta` before closing.
  private func stopActiveTransfersLocked(taskId: String, flushMeta: Bool) {
    activeTaskIds.remove(taskId)
    _ = nextGenerationLocked(for: taskId)
    if let probeId = taskIdToProbeSessionId.removeValue(forKey: taskId),
      let probe = activeProbes.removeValue(forKey: probeId)
    {
      probe.stoppedIntentionally = true
      probe.dataTask.cancel()
      releaseConnectionPermitLocked()
    }
    if let sessionTaskId = taskIdToSingleSessionId.removeValue(forKey: taskId),
      let transfer = activeSingleSessions.removeValue(forKey: sessionTaskId)
    {
      transfer.stoppedIntentionally = true
      transfer.dataTask.cancel()
      try? transfer.fileHandle?.synchronize()
      try? transfer.fileHandle?.close()
      transfer.fileHandle = nil
      releaseConnectionPermitLocked()
    }
    if let ctx = activeMultipartContexts.removeValue(forKey: taskId) {
      ctx.aborted = true
      ctx.pendingPermitCount = 0
      let chunkTasks = Array(ctx.activeChunkTasks.values)
      ctx.activeChunkTasks.removeAll()
      for ct in chunkTasks {
        chunkSessionToContext.removeValue(forKey: ct.dataTask.taskIdentifier)
        ct.stoppedIntentionally = true
        ct.dataTask.cancel()
        releaseConnectionPermitLocked()
      }
      for chunk in ctx.state.chunks where chunk.status == "running" {
        chunk.status = "paused"
      }
      if flushMeta {
        Self.writeSidecarMetadata(savePath: ctx.savePath, metadata: ctx.state)
      }
      ctx.writer.close()
    }
  }

  /// 根据请求字典创建或重置任务记录并持久化入队。
  ///
  /// Creates or resets a [TaskRecord] from a request map and persists it.
  ///
  /// - Parameter args: 下载请求参数字典 / Request argument dictionary.
  /// - Returns: 创建后的任务记录 / Newly created [TaskRecord].
  private func createOrResetTaskLocked(from args: [String: Any]) -> TaskRecord {
    let url = (args["url"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
    let rawId = (args["taskId"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines)
    let taskId = (rawId?.isEmpty == false) ? rawId! : UUID().uuidString

    let previousSavePath = tasks[taskId]?.savePath
    stopActiveTransfersLocked(taskId: taskId, flushMeta: false)
    canceledDeletePartialTaskIds.remove(taskId)

    let rawDir = (args["saveDirectory"] as? String)?.trimmingCharacters(
      in: .whitespacesAndNewlines
    )
    let dirURL: URL
    if let d = rawDir, !d.isEmpty {
      dirURL = URL(fileURLWithPath: d, isDirectory: true)
    } else {
      dirURL = Self.defaultDownloadDirectory()
    }
    try? FileManager.default.createDirectory(at: dirURL, withIntermediateDirectories: true)

    let rawFileName = (args["fileName"] as? String)?.trimmingCharacters(
      in: .whitespacesAndNewlines
    )
    let initialName =
      (rawFileName?.isEmpty == false)
      ? Self.sanitizeFileName(rawFileName!)
      : Self.inferFileName(from: url)
    let conflict = args["conflictResolution"] as? String ?? "overwrite"
    let resolvedURL = Self.resolveDestinationURL(
      dir: dirURL,
      fileName: initialName,
      conflictResolution: conflict
    )
    if let prevPath = previousSavePath, prevPath != resolvedURL.path {
      try? FileManager.default.removeItem(atPath: prevPath + ".part")
      Self.deleteSidecarFiles(savePath: prevPath)
    }
    try? FileManager.default.removeItem(atPath: resolvedURL.path + ".part")
    Self.deleteSidecarFiles(savePath: resolvedURL.path)

    var mergedHeaders = defaultHeaders
    if let customHeaders = args["headers"] as? [String: Any] {
      for (k, v) in customHeaders {
        mergedHeaders[k] = "\(v)"
      }
    }

    var meta: [String: String] = [:]
    if let rawMeta = args["metadata"] as? [String: Any] {
      for (k, v) in rawMeta {
        meta[k] = "\(v)"
      }
    }

    let notifMap = args["notificationConfig"] as? [String: Any]
    let notif = NotificationConfigRecord(from: notifMap)
    let reqMultipart = (args["multipartConfig"] as? [String: Any]).map {
      MultipartConfigRecord(from: $0)
    }
    let reqMaxBps = (args["maxBytesPerSecond"] as? NSNumber)?.int64Value
    let reqRetryDelay = (args["retryBaseDelayMs"] as? NSNumber)?.int64Value
    let reqExpectedSize = (args["expectedFileSize"] as? NSNumber)?.int64Value

    let now = Self.nowMs()
    let allowPause = args["allowPause"] as? Bool ?? true

    let record = TaskRecord(
      taskId: taskId,
      url: url,
      saveDirectory: dirURL.path,
      fileName: resolvedURL.lastPathComponent,
      savePath: resolvedURL.path,
      status: "queued",
      group: args["group"] as? String ?? "default",
      priority: args["priority"] as? String ?? "normal",
      conflictResolution: conflict,
      method: args["method"] as? String ?? "GET",
      postBody: args["postBody"] as? String,
      downloadedBytes: 0,
      totalBytes: (reqExpectedSize ?? -1) > 0 ? reqExpectedSize! : -1,
      progress: 0.0,
      bytesPerSecond: 0.0,
      estimatedRemainingMs: -1,
      retryCount: 0,
      maxRetries: max(0, args["maxRetries"] as? Int ?? 2),
      supportsResume: allowPause,
      allowPause: allowPause,
      requiresUnmeteredNetwork: args["requiresUnmeteredNetwork"] as? Bool ?? false,
      expectedChecksum: (args["expectedChecksum"] as? String)?.trimmingCharacters(
        in: .whitespacesAndNewlines
      ),
      checksumAlgorithm: args["checksumAlgorithm"] as? String ?? "sha256",
      computedChecksum: nil,
      mimeType: nil,
      eTag: nil,
      lastModified: nil,
      error: nil,
      createdAtMs: now,
      updatedAtMs: now,
      completedAtMs: nil,
      headers: mergedHeaders,
      metadata: meta,
      notificationConfig: notif,
      multipartConfig: reqMultipart,
      maxBytesPerSecond: reqMaxBps,
      retryBaseDelayMs: reqRetryDelay,
      expectedFileSize: reqExpectedSize
    )

    tasks[taskId] = record
    persistTasksLocked()
    emitTaskUpdate(record)
    return record
  }

  /// 暂停指定任务并同步精确的已下载字节数（优先读取 `.part.meta` 避免预分配虚高）。
  ///
  /// Pauses [taskId] and synchronizes accurate downloaded bytes from sidecar metadata.
  ///
  /// - Parameter taskId: 任务唯一 ID / Task identifier.
  /// - Returns: 更新后的任务记录 / Updated [TaskRecord], or `nil`.
  private func pauseLocked(taskId: String) -> TaskRecord? {
    guard let record = tasks[taskId] else { return nil }
    guard record.status == "running" || record.status == "queued" else { return record }

    stopActiveTransfersLocked(taskId: taskId, flushMeta: true)
    syncDownloadedBytesFromDiskLocked(record)

    record.status = "paused"
    record.bytesPerSecond = 0.0
    record.estimatedRemainingMs = -1
    record.activeChunkCount = 0
    record.updatedAtMs = Self.nowMs()
    persistTasksLocked()
    emitTaskUpdate(record)
    return record
  }

  /// 恢复已暂停或失败的任务并重新入队。
  ///
  /// Resumes a paused or failed task and re-enqueues it.
  ///
  /// - Parameter taskId: 任务唯一 ID / Task identifier.
  /// - Returns: 更新后的任务记录 / Updated [TaskRecord], or `nil`.
  private func resumeLocked(taskId: String) -> TaskRecord? {
    guard let record = tasks[taskId] else { return nil }
    guard record.status == "paused" || record.status == "failed" else { return record }

    syncDownloadedBytesFromDiskLocked(record)

    record.status = "queued"
    record.error = nil
    record.activeChunkCount = 0
    record.updatedAtMs = Self.nowMs()
    persistTasksLocked()
    emitTaskUpdate(record)
    return record
  }

  /// 取消任务并按需清理 `.part` 与 `.part.meta` 文件。
  ///
  /// Cancels [taskId] and optionally removes `.part` and `.part.meta` files.
  ///
  /// - Parameters:
  ///   - taskId: 任务唯一 ID / Task identifier.
  ///   - deletePartialFile: 是否删除临时文件 / Whether to delete partial files.
  /// - Returns: 更新后的任务记录 / Updated [TaskRecord], or `nil`.
  private func cancelLocked(taskId: String, deletePartialFile: Bool) -> TaskRecord? {
    guard let record = tasks[taskId] else { return nil }
    if record.status == "completed" || record.status == "canceled" {
      return record
    }

    stopActiveTransfersLocked(taskId: taskId, flushMeta: !deletePartialFile)

    if deletePartialFile {
      canceledDeletePartialTaskIds.insert(taskId)
      try? FileManager.default.removeItem(atPath: record.savePath + ".part")
      Self.deleteSidecarFiles(savePath: record.savePath)
      record.downloadedBytes = 0
      record.progress = 0.0
      record.isMultipart = false
      record.chunkCount = 1
      record.chunks = []
    }

    record.status = "canceled"
    record.bytesPerSecond = 0.0
    record.estimatedRemainingMs = -1
    record.activeChunkCount = 0
    record.updatedAtMs = Self.nowMs()
    persistTasksLocked()
    emitTaskUpdate(record)
    return record
  }

  /// 重试失败或已取消的任务。
  ///
  /// Retries a failed or canceled task.
  ///
  /// - Parameter taskId: 任务唯一 ID / Task identifier.
  /// - Returns: 更新后的任务记录 / Updated [TaskRecord], or `nil`.
  private func retryLocked(taskId: String) -> TaskRecord? {
    guard let record = tasks[taskId] else { return nil }
    stopActiveTransfersLocked(taskId: taskId, flushMeta: true)
    canceledDeletePartialTaskIds.remove(taskId)

    let partPath = record.savePath + ".part"
    if record.allowPause && FileManager.default.fileExists(atPath: partPath) {
      syncDownloadedBytesFromDiskLocked(record)
    } else {
      try? FileManager.default.removeItem(atPath: partPath)
      Self.deleteSidecarFiles(savePath: record.savePath)
      record.downloadedBytes = 0
      record.progress = 0.0
      record.eTag = nil
      record.lastModified = nil
      record.isMultipart = false
      record.chunkCount = 1
      record.chunks = []
    }

    record.status = "queued"
    record.retryCount = 0
    record.error = nil
    record.bytesPerSecond = 0.0
    record.estimatedRemainingMs = -1
    record.activeChunkCount = 0
    record.updatedAtMs = Self.nowMs()
    persistTasksLocked()
    emitTaskUpdate(record)
    return record
  }

  /// 从任务存储中移除指定任务并清理临时文件。
  ///
  /// Removes [taskId] from the store and cleans up partial/destination files.
  ///
  /// - Parameters:
  ///   - taskId: 任务唯一 ID / Task identifier.
  ///   - deleteFile: 是否删除已下载目标文件 / Whether to delete the destination file.
  /// - Returns: 移除成功返回 `true` / `true` if removed.
  private func removeTaskLocked(taskId: String, deleteFile: Bool) -> Bool {
    stopActiveTransfersLocked(taskId: taskId, flushMeta: false)
    canceledDeletePartialTaskIds.insert(taskId)
    guard let removed = tasks.removeValue(forKey: taskId) else { return false }
    try? FileManager.default.removeItem(atPath: removed.savePath + ".part")
    Self.deleteSidecarFiles(savePath: removed.savePath)
    if deleteFile {
      try? FileManager.default.removeItem(atPath: removed.savePath)
    }
    persistTasksLocked()
    return true
  }

  // MARK: - Queue Scheduler

  /// 按优先级与任务并发上限调度待下载任务。
  ///
  /// Schedules queued tasks ordered by priority and creation time up to `maxConcurrentTasks`.
  private func scheduleQueueLocked() {
    let runningCount = activeTaskCountLocked()
    let available = maxConcurrentTasks - runningCount
    if available <= 0 {
      updateBackgroundKeepAliveLocked()
      return
    }

    let candidates = tasks.values
      .filter { $0.status == "queued" && !isTaskActiveLocked($0.taskId) }
      .sorted {
        let p0 = Self.priorityLevel($0.priority)
        let p1 = Self.priorityLevel($1.priority)
        if p0 != p1 { return p0 > p1 }
        return $0.createdAtMs < $1.createdAtMs
      }
      .prefix(available)

    for record in candidates {
      startTaskTransferLocked(record)
    }
    updateBackgroundKeepAliveLocked()
  }

  /// 启动单个任务的下载流程：冲突处理、网络与空间预检、断点恢复、分片探测或单流下载。
  ///
  /// Initiates a task's download flow including conflict handling, network/disk checks,
  /// multipart resumption/probing, or single-stream transfer.
  ///
  /// - Parameter record: 目标任务记录 / Target [TaskRecord].
  private func startTaskTransferLocked(_ record: TaskRecord) {
    let destURL = URL(fileURLWithPath: record.savePath)
    try? FileManager.default.createDirectory(
      at: destURL.deletingLastPathComponent(),
      withIntermediateDirectories: true
    )

    if FileManager.default.fileExists(atPath: record.savePath) {
      switch record.conflictResolution {
      case "skip":
        let size =
          (try? FileManager.default.attributesOfItem(atPath: record.savePath)[.size] as? NSNumber)?
          .int64Value ?? 0
        record.downloadedBytes = size
        record.totalBytes = size
        record.progress = 1.0
        record.bytesPerSecond = 0.0
        record.estimatedRemainingMs = 0
        record.activeChunkCount = 0
        record.status = "completed"
        let now = Self.nowMs()
        record.updatedAtMs = now
        record.completedAtMs = now
        persistTasksLocked()
        emitTaskUpdate(record)
        postNotificationIfNeeded(for: record)
        return

      case "fail":
        failTaskLocked(
          record,
          code: "file_exists",
          message: "Destination file already exists at \(record.savePath)",
          httpStatus: nil,
          recoverable: false
        )
        return

      case "uniqueName":
        let unique = Self.resolveDestinationURL(
          dir: URL(fileURLWithPath: record.saveDirectory, isDirectory: true),
          fileName: record.fileName,
          conflictResolution: "uniqueName"
        )
        record.fileName = unique.lastPathComponent
        record.savePath = unique.path

      default:
        break
      }
    }

    if record.requiresUnmeteredNetwork && (!isNetworkAvailable || isNetworkExpensive) {
      failTaskLocked(
        record,
        code: "unmetered_network_required",
        message: "Active connection is metered/cellular while requiresUnmeteredNetwork is enabled.",
        httpStatus: nil,
        recoverable: true
      )
      return
    }

    guard let requestURL = URL(string: record.url) else {
      failTaskLocked(
        record,
        code: "invalid_url",
        message: "Malformed download URL: \(record.url)",
        httpStatus: nil,
        recoverable: false
      )
      return
    }

    // 提前磁盘空间预检 / Early disk space check using expectedFileSize
    if checkDiskSpace, let expectedSize = record.expectedFileSize, expectedSize > 0 {
      let existingLen = Self.fileSize(atPath: record.savePath + ".part")
      let required = max(0, expectedSize - existingLen)
      if !Self.hasEnoughDiskSpace(directoryPath: record.saveDirectory, requiredBytes: required) {
        failTaskLocked(
          record,
          code: "insufficient_storage",
          message: "Insufficient disk space: required \(required) bytes",
          httpStatus: nil,
          recoverable: false
        )
        return
      }
    }

    let effectiveMp = record.multipartConfig ?? multipartConfig
    let canUseMultipart =
      effectiveMp.enabled
      && effectiveMp.threadsPerTask > 1
      && record.method.uppercased() == "GET"

    activeTaskIds.insert(record.taskId)
    _ = nextGenerationLocked(for: record.taskId)
    record.status = "running"
    record.updatedAtMs = Self.nowMs()
    emitTaskUpdate(record)

    if !canUseMultipart {
      startSingleStreamLocked(record: record, requestURL: requestURL)
      return
    }

    // 断点续传检测 / Check existing valid .part + .part.meta
    let partPath = record.savePath + ".part"
    if record.allowPause,
      FileManager.default.fileExists(atPath: partPath),
      let sidecar = Self.readSidecarMetadata(savePath: record.savePath),
      sidecar.isValid(for: record.url)
    {
      startMultipartLocked(
        record: record,
        mp: effectiveMp,
        state: sidecar,
        allowResetOnChange: true
      )
      return
    }

    // 发起分片能力探测 / Start server Range probe
    let useHeadFirst =
      (effectiveMp.probeStrategy == "headFirst" || effectiveMp.probeStrategy == "headOnly")
    startProbeLocked(
      record: record,
      requestURL: requestURL,
      mp: effectiveMp,
      isHeadProbe: useHeadFirst,
      allowResetOnChange: true
    )
  }

  /// 发起分片探测请求（`HEAD` 或 `GET` + `Range: bytes=0-0`）。
  ///
  /// Launches a multipart probe request (`HEAD` or `GET` with `Range: bytes=0-0`).
  ///
  /// - Parameters:
  ///   - record: 任务记录 / Target [TaskRecord].
  ///   - requestURL: 请求 URL / Parsed request URL.
  ///   - mp: 生效的分片配置 / Effective [MultipartConfigRecord].
  ///   - isHeadProbe: 是否为 `HEAD` 探测 / Whether this probe uses `HEAD`.
  ///   - allowResetOnChange: 后续分片是否允许因远端变更重置 / Whether auto-reset on remote change is allowed.
  private func startProbeLocked(
    record: TaskRecord,
    requestURL: URL,
    mp: MultipartConfigRecord,
    isHeadProbe: Bool,
    allowResetOnChange: Bool
  ) {
    let taskId = record.taskId
    acquireConnectionPermitLocked { [weak self] in
      guard let self = self else { return }
      guard let current = self.tasks[taskId], current.status == "running" else {
        self.releaseConnectionPermitLocked()
        return
      }
      var req = URLRequest(url: requestURL)
      req.httpMethod = isHeadProbe ? "HEAD" : "GET"
      req.timeoutInterval = Double(self.readTimeoutMs) / 1000.0
      req.setValue(self.userAgent, forHTTPHeaderField: "User-Agent")
      for (k, v) in current.headers {
        req.setValue(v, forHTTPHeaderField: k)
      }
      req.setValue("identity", forHTTPHeaderField: "Accept-Encoding")
      if !isHeadProbe {
        req.setValue("bytes=0-0", forHTTPHeaderField: "Range")
      }

      let dataTask = self.urlSession.dataTask(with: req)
      let probe = ActiveProbeTransfer(
        taskId: taskId,
        requestURL: requestURL,
        dataTask: dataTask,
        mp: mp,
        isHeadProbe: isHeadProbe,
        allowResetOnChange: allowResetOnChange
      )
      self.activeProbes[dataTask.taskIdentifier] = probe
      self.taskIdToProbeSessionId[taskId] = dataTask.taskIdentifier
      self.redirectCounts[dataTask.taskIdentifier] = 0
      dataTask.resume()
    }
  }

  /// 启动常规单流下载请求（支持断点续传）。
  ///
  /// Starts a standard single-stream download request with HTTP `Range` resumption support.
  ///
  /// - Parameters:
  ///   - record: 任务记录 / Target [TaskRecord].
  ///   - requestURL: 请求 URL / Parsed request URL.
  private func startSingleStreamLocked(record: TaskRecord, requestURL: URL) {
    let taskId = record.taskId
    acquireConnectionPermitLocked { [weak self] in
      guard let self = self else { return }
      guard let current = self.tasks[taskId], current.status == "running" else {
        self.releaseConnectionPermitLocked()
        return
      }
      let partPath = current.savePath + ".part"
      if FileManager.default.fileExists(atPath: current.savePath + ".part.meta") {
        try? FileManager.default.removeItem(atPath: partPath)
        Self.deleteSidecarFiles(savePath: current.savePath)
        current.eTag = nil
        current.lastModified = nil
      }
      let existingOffset = current.allowPause ? Self.fileSize(atPath: partPath) : 0

      var urlRequest = URLRequest(url: requestURL)
      urlRequest.httpMethod = current.method
      urlRequest.timeoutInterval = Double(self.readTimeoutMs) / 1000.0
      urlRequest.setValue(self.userAgent, forHTTPHeaderField: "User-Agent")
      for (k, v) in current.headers {
        urlRequest.setValue(v, forHTTPHeaderField: k)
      }
      urlRequest.setValue("identity", forHTTPHeaderField: "Accept-Encoding")
      if existingOffset > 0 {
        urlRequest.setValue("bytes=\(existingOffset)-", forHTTPHeaderField: "Range")
        if let eTag = current.eTag, !eTag.isEmpty {
          urlRequest.setValue(eTag, forHTTPHeaderField: "If-Range")
        }
      }
      if current.method.uppercased() == "POST", let body = current.postBody, !body.isEmpty {
        urlRequest.httpBody = body.data(using: .utf8)
      }

      let dataTask = self.urlSession.dataTask(with: urlRequest)
      let taskLimiter = (current.maxBytesPerSecond ?? 0) > 0
        ? TokenBucketThrottle(bytesPerSecond: current.maxBytesPerSecond!) : nil
      let transfer = ActiveTransfer(
        taskId: taskId,
        dataTask: dataTask,
        requestedOffset: existingOffset,
        taskThrottle: taskLimiter
      )
      self.activeSingleSessions[dataTask.taskIdentifier] = transfer
      self.taskIdToSingleSessionId[taskId] = dataTask.taskIdentifier
      self.redirectCounts[dataTask.taskIdentifier] = 0
      dataTask.resume()
    }
  }

  /// 初始化并启动多线程分片下载上下文。
  ///
  /// Initializes a [MultipartSessionContext], preallocates `.part` if enabled, and dispatches chunk workers.
  ///
  /// - Parameters:
  ///   - record: 任务记录 / Target [TaskRecord].
  ///   - mp: 生效的分片配置 / Effective [MultipartConfigRecord].
  ///   - state: 分片元数据状态 / Initial or resumed [SidecarMetadata].
  ///   - allowResetOnChange: 远端变更时是否允许自动重置 / Whether to auto-reset once on remote change.
  private func startMultipartLocked(
    record: TaskRecord,
    mp: MultipartConfigRecord,
    state: SidecarMetadata,
    allowResetOnChange: Bool
  ) {
    let partPath = record.savePath + ".part"
    if checkDiskSpace && state.totalBytes > 0 {
      let existingLen = Self.fileSize(atPath: partPath)
      let required = max(0, state.totalBytes - existingLen)
      if !Self.hasEnoughDiskSpace(directoryPath: record.saveDirectory, requiredBytes: required) {
        failTaskLocked(
          record,
          code: "insufficient_storage",
          message: "Insufficient disk space: required \(required) bytes",
          httpStatus: nil,
          recoverable: false
        )
        scheduleQueueLocked()
        return
      }
    }

    guard let writer = PositionalFileWriter(path: partPath) else {
      failTaskLocked(
        record,
        code: "disk_error",
        message: "Unable to open partial file for writing at \(partPath)",
        httpStatus: nil,
        recoverable: false
      )
      scheduleQueueLocked()
      return
    }

    if mp.preallocateFile && state.totalBytes > 0 {
      let existingLen = Self.fileSize(atPath: partPath)
      if existingLen < state.totalBytes {
        if !writer.preallocate(totalBytes: state.totalBytes) {
          writer.close()
          failTaskLocked(
            record,
            code: "disk_error",
            message: "Failed to preallocate partial file to \(state.totalBytes) bytes",
            httpStatus: nil,
            recoverable: false
          )
          scheduleQueueLocked()
          return
        }
      }
    }

    var pendingIndices: [Int] = []
    var initialDownloaded: Int64 = 0
    for chunk in state.chunks {
      initialDownloaded += chunk.downloadedBytes
      if !chunk.isCompleted {
        if chunk.status == "running" || chunk.status == "failed" {
          chunk.status = "pending"
        }
        pendingIndices.append(chunk.index)
      }
    }

    record.isMultipart = true
    record.chunkCount = state.chunks.count
    record.totalBytes = state.totalBytes
    record.downloadedBytes = initialDownloaded
    record.progress =
      state.totalBytes > 0
      ? min(1.0, max(0.0, Double(initialDownloaded) / Double(state.totalBytes))) : 0.0
    record.supportsResume = record.allowPause
    record.eTag = state.eTag ?? record.eTag
    record.lastModified = state.lastModified ?? record.lastModified
    record.chunks = state.chunks.map { $0.copy() }
    record.updatedAtMs = Self.nowMs()

    Self.writeSidecarMetadata(savePath: record.savePath, metadata: state)
    emitTaskUpdate(record)

    if pendingIndices.isEmpty {
      writer.close()
      finalizeCompletedFileLocked(record: record)
      return
    }

    let taskLimiter = (record.maxBytesPerSecond ?? 0) > 0
      ? TokenBucketThrottle(bytesPerSecond: record.maxBytesPerSecond!) : nil
    let ctx = MultipartSessionContext(
      taskId: record.taskId,
      savePath: record.savePath,
      mp: mp,
      state: state,
      writer: writer,
      pendingChunkIndices: pendingIndices,
      allowResetOnChange: allowResetOnChange,
      initialDownloaded: initialDownloaded,
      taskThrottle: taskLimiter
    )
    activeMultipartContexts[record.taskId] = ctx
    dispatchNextChunksLocked(ctx: ctx)
  }

  /// 按 `threadsPerTask` 与工作窃取队列派发待下载分片。
  ///
  /// Dispatches pending chunks up to `mp.threadsPerTask` from the work-stealing queue.
  ///
  /// - Parameter ctx: 分片会话上下文 / Active [MultipartSessionContext].
  private func dispatchNextChunksLocked(ctx: MultipartSessionContext) {
    guard !ctx.aborted else { return }
    guard let record = tasks[ctx.taskId], record.status == "running" else { return }
    guard let requestURL = URL(string: record.url) else { return }

    while (ctx.activeChunkTasks.count + ctx.pendingPermitCount) < ctx.mp.threadsPerTask
      && !ctx.pendingChunkIndices.isEmpty
    {
      let chunkIdx = ctx.pendingChunkIndices.removeFirst()
      guard chunkIdx >= 0 && chunkIdx < ctx.state.chunks.count else { continue }
      let chunk = ctx.state.chunks[chunkIdx]
      if chunk.isCompleted { continue }
      chunk.status = "running"
      ctx.pendingPermitCount += 1

      let taskId = ctx.taskId
      acquireConnectionPermitLocked { [weak self] in
        guard let self = self else { return }
        ctx.pendingPermitCount = max(0, ctx.pendingPermitCount - 1)
        guard let activeCtx = self.activeMultipartContexts[taskId],
          activeCtx === ctx,
          !activeCtx.aborted,
          let current = self.tasks[taskId],
          current.status == "running"
        else {
          self.releaseConnectionPermitLocked()
          return
        }

        let rangeStart = chunk.startByte + chunk.downloadedBytes
        let rangeEnd = chunk.endByte
        var req = URLRequest(url: requestURL)
        req.httpMethod = "GET"
        req.timeoutInterval = Double(self.readTimeoutMs) / 1000.0
        req.setValue(self.userAgent, forHTTPHeaderField: "User-Agent")
        for (k, v) in current.headers {
          req.setValue(v, forHTTPHeaderField: k)
        }
        req.setValue("identity", forHTTPHeaderField: "Accept-Encoding")
        req.setValue("bytes=\(rangeStart)-\(rangeEnd)", forHTTPHeaderField: "Range")
        if activeCtx.mp.validateRangeConsistency,
          let validator = activeCtx.state.eTag ?? activeCtx.state.lastModified,
          !validator.isEmpty
        {
          req.setValue(validator, forHTTPHeaderField: "If-Range")
        }

        let dataTask = self.urlSession.dataTask(with: req)
        let ct = ActiveChunkTransfer(
          taskId: taskId,
          context: activeCtx,
          chunk: chunk,
          dataTask: dataTask,
          requestedStart: rangeStart
        )
        activeCtx.activeChunkTasks[dataTask.taskIdentifier] = ct
        self.chunkSessionToContext[dataTask.taskIdentifier] = ct
        self.redirectCounts[dataTask.taskIdentifier] = 0
        current.activeChunkCount = activeCtx.activeChunkTasks.count
        dataTask.resume()
      }
    }
  }

  // MARK: - URLSessionDataDelegate

  /// 拦截 HTTP 重定向并严格执行 `maxRedirects` 上限。
  ///
  /// Enforces the configured `maxRedirects` limit per request.
  ///
  /// - Parameters:
  ///   - session: 当前会话 / URLSession instance.
  ///   - task: 触发重定向的任务 / Redirecting task.
  ///   - response: 原始重定向响应 / HTTP redirect response.
  ///   - request: 建议的新请求 / Proposed redirected request.
  ///   - completionHandler: 允许或停止重定向回调 / Completion handler.
  public func urlSession(
    _ session: URLSession,
    task: URLSessionTask,
    willPerformHTTPRedirection response: HTTPURLResponse,
    newRequest request: URLRequest,
    completionHandler: @escaping (URLRequest?) -> Void
  ) {
    stateQueue.async {
      let currentCount = self.redirectCounts[task.taskIdentifier] ?? 0
      if currentCount >= self.maxRedirects {
        completionHandler(nil)
      } else {
        self.redirectCounts[task.taskIdentifier] = currentCount + 1
        completionHandler(request)
      }
    }
  }

  /// 处理响应头：分别路由至探测流、分片流或单流下载。
  ///
  /// Routes HTTP response headers to probe handling, chunk handling, or single-stream handling.
  ///
  /// - Parameters:
  ///   - session: 当前会话 / URLSession instance.
  ///   - dataTask: 数据任务 / Data task receiving the response.
  ///   - response: HTTP 响应对象 / Received URLResponse.
  ///   - completionHandler: 响应处置回调 / Response disposition callback.
  public func urlSession(
    _ session: URLSession,
    dataTask: URLSessionDataTask,
    didReceive response: URLResponse,
    completionHandler: @escaping (URLSession.ResponseDisposition) -> Void
  ) {
    stateQueue.async {
      let tid = dataTask.taskIdentifier

      // 1. 探测请求响应 / Probe response
      if let probe = self.activeProbes[tid] {
        self.handleProbeResponseLocked(
          probe: probe,
          response: response,
          completionHandler: completionHandler
        )
        return
      }

      // 2. 分片请求响应 / Multipart chunk response
      if let ct = self.chunkSessionToContext[tid] {
        self.handleChunkResponseLocked(
          ct: ct,
          response: response,
          completionHandler: completionHandler
        )
        return
      }

      // 3. 单流请求响应 / Single-stream response
      guard let transfer = self.activeSingleSessions[tid],
        let record = self.tasks[transfer.taskId]
      else {
        completionHandler(.cancel)
        return
      }
      self.handleSingleStreamResponseLocked(
        transfer: transfer,
        record: record,
        response: response,
        completionHandler: completionHandler
      )
    }
  }

  /// 处理探测请求的响应头；若 `rangeGet` 收到 `200 OK` 且允许降级，直接无缝升级为单流下载避免二次请求。
  ///
  /// Handles probe response headers, seamlessly promoting `200 OK` responses into single-stream
  /// transfers when `fallbackToSingleStream` is enabled.
  ///
  /// - Parameters:
  ///   - probe: 探测上下文 / Active [ActiveProbeTransfer].
  ///   - response: HTTP 响应 / Received URLResponse.
  ///   - completionHandler: 响应处置回调 / Disposition callback.
  private func handleProbeResponseLocked(
    probe: ActiveProbeTransfer,
    response: URLResponse,
    completionHandler: @escaping (URLSession.ResponseDisposition) -> Void
  ) {
    guard let record = tasks[probe.taskId], !probe.stoppedIntentionally else {
      completionHandler(.cancel)
      return
    }
    let httpResp = response as? HTTPURLResponse
    let statusCode = httpResp?.statusCode ?? 200
    probe.httpStatusCode = statusCode
    probe.eTag = httpResp?.value(forHTTPHeaderField: "ETag")
    probe.lastModified = httpResp?.value(forHTTPHeaderField: "Last-Modified")
    probe.mimeType = response.mimeType

    if probe.isHeadProbe {
      let acceptRanges = httpResp?.value(forHTTPHeaderField: "Accept-Ranges") ?? ""
      let contentLen = response.expectedContentLength
      if (200...299).contains(statusCode)
        && acceptRanges.lowercased().contains("bytes")
        && contentLen > 0
      {
        probe.resolvedTotalBytes = contentLen
        probe.headSupportedRange = true
      }
      completionHandler(.allow)
      return
    }

    // rangeGet 探测 / rangeGet probe
    if statusCode == 206 {
      let contentRange = httpResp?.value(forHTTPHeaderField: "Content-Range")
      probe.resolvedTotalBytes = Self.parseTotalFromContentRange(contentRange)
      probe.rangeGetSupported = true
      probe.stoppedIntentionally = true
      completionHandler(.cancel)
      return
    }

    if statusCode == 200 {
      if probe.mp.fallbackToSingleStream {
        // 直接复用当前 200 OK 响应流升级为单流下载 / Promote directly to single-stream
        let tid = probe.dataTask.taskIdentifier
        activeProbes.removeValue(forKey: tid)
        taskIdToProbeSessionId.removeValue(forKey: probe.taskId)
        let taskLimiter = (record.maxBytesPerSecond ?? 0) > 0
          ? TokenBucketThrottle(bytesPerSecond: record.maxBytesPerSecond!) : nil
        let transfer = ActiveTransfer(
          taskId: probe.taskId,
          dataTask: probe.dataTask,
          requestedOffset: 0,
          taskThrottle: taskLimiter
        )
        activeSingleSessions[tid] = transfer
        taskIdToSingleSessionId[probe.taskId] = tid
        handleSingleStreamResponseLocked(
          transfer: transfer,
          record: record,
          response: response,
          completionHandler: completionHandler
        )
        return
      } else {
        probe.rangeGetFailedUnsupported = true
        probe.stoppedIntentionally = true
        completionHandler(.cancel)
        return
      }
    }

    probe.stoppedIntentionally = true
    completionHandler(.cancel)
  }

  /// 校验单个分片的 HTTP 206 响应头及 `ETag`/`Last-Modified` 一致性。
  ///
  /// Validates a chunk's `206 Partial Content` status and `ETag`/`Last-Modified` consistency.
  ///
  /// - Parameters:
  ///   - ct: 活跃分片传输对象 / Active [ActiveChunkTransfer].
  ///   - response: HTTP 响应 / Received URLResponse.
  ///   - completionHandler: 响应处置回调 / Disposition callback.
  private func handleChunkResponseLocked(
    ct: ActiveChunkTransfer,
    response: URLResponse,
    completionHandler: @escaping (URLSession.ResponseDisposition) -> Void
  ) {
    guard !ct.stoppedIntentionally, !ct.context.aborted else {
      completionHandler(.cancel)
      return
    }
    let httpResp = response as? HTTPURLResponse
    let statusCode = httpResp?.statusCode ?? 200
    ct.httpStatusCode = statusCode

    if statusCode == 200 {
      ct.remoteChanged = true
      completionHandler(.cancel)
      return
    }

    if statusCode == 416 {
      if ct.context.mp.validateRangeConsistency {
        ct.remoteChanged = true
      }
      completionHandler(.cancel)
      return
    }

    if statusCode != 206 {
      completionHandler(.cancel)
      return
    }

    let contentRange = httpResp?.value(forHTTPHeaderField: "Content-Range")
    let parsedRange = Self.parseContentRange(contentRange)
    let expectedTotal = ct.context.state.totalBytes
    if parsedRange == nil
      || parsedRange!.start != ct.requestedStart
      || (parsedRange!.total > 0 && expectedTotal > 0 && parsedRange!.total != expectedTotal)
    {
      if ct.context.mp.validateRangeConsistency {
        ct.remoteChanged = true
      } else {
        ct.rangeNotSupported = true
      }
      completionHandler(.cancel)
      return
    }

    if ct.context.mp.validateRangeConsistency {
      let respETag = httpResp?.value(forHTTPHeaderField: "ETag")
      let respLastMod = httpResp?.value(forHTTPHeaderField: "Last-Modified")
      if let expectedEtag = ct.context.state.eTag, !expectedEtag.isEmpty,
        let got = respETag, !got.isEmpty, got != expectedEtag
      {
        ct.remoteChanged = true
        completionHandler(.cancel)
        return
      }
      if (ct.context.state.eTag == nil || ct.context.state.eTag!.isEmpty),
        let expectedLm = ct.context.state.lastModified, !expectedLm.isEmpty,
        let gotLm = respLastMod, !gotLm.isEmpty, gotLm != expectedLm
      {
        ct.remoteChanged = true
        completionHandler(.cancel)
        return
      }
    }

    completionHandler(.allow)
  }

  /// 处理单流下载的 HTTP 响应头，执行磁盘预检并准备 `.part` 写入句柄。
  ///
  /// Handles single-stream HTTP response headers, checks disk space, and opens `.part` for writing.
  ///
  /// - Parameters:
  ///   - transfer: 单流传输对象 / Active [ActiveTransfer].
  ///   - record: 任务记录 / Target [TaskRecord].
  ///   - response: HTTP 响应 / Received URLResponse.
  ///   - completionHandler: 响应处置回调 / Disposition callback.
  private func handleSingleStreamResponseLocked(
    transfer: ActiveTransfer,
    record: TaskRecord,
    response: URLResponse,
    completionHandler: @escaping (URLSession.ResponseDisposition) -> Void
  ) {
    let httpResp = response as? HTTPURLResponse
    let statusCode = httpResp?.statusCode ?? 200
    transfer.httpStatusCode = statusCode

    if statusCode == 416 {
      try? FileManager.default.removeItem(atPath: record.savePath + ".part")
      Self.deleteSidecarFiles(savePath: record.savePath)
      record.downloadedBytes = 0
      record.eTag = nil
      completionHandler(.cancel)
      return
    }

    if !(200...299).contains(statusCode) {
      completionHandler(.cancel)
      return
    }

    let isPartial = (statusCode == 206 && transfer.requestedOffset > 0)
    let expectedContentLength = response.expectedContentLength
    let totalBytes: Int64
    if expectedContentLength > 0 {
      totalBytes =
        isPartial ? (transfer.requestedOffset + expectedContentLength) : expectedContentLength
    } else {
      totalBytes = -1
    }

    let partPath = record.savePath + ".part"
    if checkDiskSpace && totalBytes > 0 {
      let existingLen = isPartial ? Self.fileSize(atPath: partPath) : 0
      let required = max(0, totalBytes - existingLen)
      if !Self.hasEnoughDiskSpace(directoryPath: record.saveDirectory, requiredBytes: required) {
        transfer.insufficientStorage = true
        completionHandler(.cancel)
        return
      }
    }

    let acceptRanges = httpResp?.value(forHTTPHeaderField: "Accept-Ranges") ?? ""
    record.isMultipart = false
    record.chunkCount = 1
    record.activeChunkCount = 1
    record.chunks = []
    record.supportsResume =
      record.allowPause && (isPartial || acceptRanges.lowercased().contains("bytes"))
    record.totalBytes = totalBytes
    record.downloadedBytes = isPartial ? transfer.requestedOffset : 0
    record.mimeType = response.mimeType
    if let eTag = httpResp?.value(forHTTPHeaderField: "ETag") {
      record.eTag = eTag
    }
    if let lm = httpResp?.value(forHTTPHeaderField: "Last-Modified") {
      record.lastModified = lm
    }

    if !isPartial || !FileManager.default.fileExists(atPath: partPath) {
      FileManager.default.createFile(atPath: partPath, contents: nil)
    }
    if let handle = FileHandle(forWritingAtPath: partPath) {
      if isPartial {
        _ = try? handle.seekToEnd()
      } else {
        try? handle.truncate(atOffset: 0)
      }
      transfer.fileHandle = handle
    }

    transfer.currentBytes = record.downloadedBytes
    transfer.lastEmitBytes = record.downloadedBytes
    transfer.lastEmitMs = Self.nowMs()
    completionHandler(.allow)
  }

  /// 接收数据块并写入磁盘（分片采用 `pwrite` 随机偏移写入，限速采用非阻塞 `suspend`/`asyncAfter`）。
  ///
  /// Handles incoming response data chunks for multipart (`pwrite`) and single-stream transfers
  /// with non-blocking bandwidth throttling.
  ///
  /// - Parameters:
  ///   - session: 当前会话 / URLSession instance.
  ///   - dataTask: 数据任务 / Data task receiving bytes.
  ///   - data: 本次收到的字节数据 / Received data chunk.
  public func urlSession(
    _ session: URLSession,
    dataTask: URLSessionDataTask,
    didReceive data: Data
  ) {
    stateQueue.async { [weak self] in
      guard let self = self else { return }
      let tid = dataTask.taskIdentifier

      // 1. 分片数据写入 / Multipart chunk positional write
      if let ct = self.chunkSessionToContext[tid] {
        guard !ct.stoppedIntentionally,
          !ct.context.aborted,
          let record = self.tasks[ct.taskId]
        else { return }

        let remaining = ct.chunk.totalBytes - ct.chunk.downloadedBytes
        if remaining <= 0 {
          return
        }
        let sliceCount = min(Int64(data.count), remaining)
        let writeData = sliceCount < Int64(data.count) ? data.prefix(Int(sliceCount)) : data
        let writeOffset = ct.chunk.startByte + ct.chunk.downloadedBytes

        if !ct.context.writer.write(data: writeData, at: writeOffset) {
          ct.writeError = "Failed to pwrite chunk \(ct.chunk.index) at offset \(writeOffset)"
          dataTask.cancel()
          return
        }

        ct.chunk.downloadedBytes += sliceCount
        ct.context.totalDownloaded += sliceCount

        let delayGlobal = self.globalThrottle.consume(bytes: sliceCount)
        let delayTask = ct.context.taskThrottle?.consume(bytes: sliceCount) ?? 0.0
        let throttleDelay = max(delayGlobal, delayTask)
        if throttleDelay > 0.005 {
          dataTask.suspend()
          self.stateQueue.asyncAfter(deadline: .now() + throttleDelay) { [weak self] in
            guard let self = self,
              let activeCt = self.chunkSessionToContext[tid],
              !activeCt.stoppedIntentionally,
              !activeCt.context.aborted
            else { return }
            dataTask.resume()
          }
        }

        let now = Self.nowMs()
        if now - ct.context.lastMetaFlushMs >= 1000
          || ct.context.totalDownloaded - ct.context.lastMetaFlushBytes >= 512 * 1024
        {
          ct.context.lastMetaFlushMs = now
          ct.context.lastMetaFlushBytes = ct.context.totalDownloaded
          Self.writeSidecarMetadata(savePath: ct.context.savePath, metadata: ct.context.state)
        }

        let elapsed = now - ct.context.lastEmitMs
        if elapsed >= self.progressUpdateIntervalMs {
          let delta = ct.context.totalDownloaded - ct.context.lastEmitBytes
          let instantSpeed = elapsed > 0 ? (Double(delta) * 1000.0 / Double(elapsed)) : 0.0
          ct.context.smoothedSpeed =
            ct.context.smoothedSpeed <= 0.0
            ? instantSpeed
            : (ct.context.smoothedSpeed * 0.65 + instantSpeed * 0.35)

          record.downloadedBytes = ct.context.totalDownloaded
          if record.totalBytes > 0 {
            record.progress = min(
              1.0,
              max(0.0, Double(ct.context.totalDownloaded) / Double(record.totalBytes))
            )
          }
          record.bytesPerSecond = ct.context.smoothedSpeed
          if record.totalBytes > ct.context.totalDownloaded && ct.context.smoothedSpeed > 1.0 {
            record.estimatedRemainingMs = Int64(
              (Double(record.totalBytes - ct.context.totalDownloaded) / ct.context.smoothedSpeed)
                * 1000.0
            )
          } else {
            record.estimatedRemainingMs = -1
          }
          record.activeChunkCount = ct.context.activeChunkTasks.count
          record.chunks = ct.context.state.chunks.map { $0.copy() }
          record.updatedAtMs = now
          self.emitTaskUpdate(record)
          ct.context.lastEmitMs = now
          ct.context.lastEmitBytes = ct.context.totalDownloaded
        }
        return
      }

      // 2. 单流数据写入 / Single-stream sequential write
      guard let transfer = self.activeSingleSessions[tid],
        !transfer.stoppedIntentionally,
        let record = self.tasks[transfer.taskId]
      else {
        return
      }

      do {
        if let handle = transfer.fileHandle {
          if #available(iOS 13.4, *) {
            try handle.write(contentsOf: data)
          } else {
            handle.write(data)
          }
        }
      } catch {
        transfer.writeError = error.localizedDescription
        dataTask.cancel()
        return
      }

      let count64 = Int64(data.count)
      transfer.currentBytes += count64

      let delayGlobal = self.globalThrottle.consume(bytes: count64)
      let delayTask = transfer.taskThrottle?.consume(bytes: count64) ?? 0.0
      let throttleDelay = max(delayGlobal, delayTask)
      if throttleDelay > 0.005 {
        dataTask.suspend()
        self.stateQueue.asyncAfter(deadline: .now() + throttleDelay) { [weak self] in
          guard let self = self,
            let activeTr = self.activeSingleSessions[tid],
            !activeTr.stoppedIntentionally
          else { return }
          dataTask.resume()
        }
      }

      let now = Self.nowMs()
      let elapsed = now - transfer.lastEmitMs
      if elapsed >= self.progressUpdateIntervalMs {
        let delta = transfer.currentBytes - transfer.lastEmitBytes
        let instantSpeed = elapsed > 0 ? (Double(delta) * 1000.0 / Double(elapsed)) : 0.0
        transfer.smoothedSpeed =
          transfer.smoothedSpeed <= 0.0
          ? instantSpeed
          : (transfer.smoothedSpeed * 0.65 + instantSpeed * 0.35)

        record.downloadedBytes = transfer.currentBytes
        if record.totalBytes > 0 {
          record.progress = min(
            1.0,
            max(0.0, Double(transfer.currentBytes) / Double(record.totalBytes))
          )
        } else {
          record.progress = -1.0
        }
        record.bytesPerSecond = transfer.smoothedSpeed
        if record.totalBytes > transfer.currentBytes && transfer.smoothedSpeed > 1.0 {
          record.estimatedRemainingMs = Int64(
            (Double(record.totalBytes - transfer.currentBytes) / transfer.smoothedSpeed) * 1000.0
          )
        } else {
          record.estimatedRemainingMs = -1
        }
        record.updatedAtMs = now
        self.emitTaskUpdate(record)
        transfer.lastEmitMs = now
        transfer.lastEmitBytes = transfer.currentBytes
      }
    }
  }

  /// 处理连接完成或错误回调：归还全局连接许可并推进探测/分片/单流状态机。
  ///
  /// Handles URLSession task completion, releases connection permits, and advances the state machine.
  ///
  /// - Parameters:
  ///   - session: 当前会话 / URLSession instance.
  ///   - task: 已结束的会话任务 / Completed URLSessionTask.
  ///   - error: 可选传输错误 / Optional transport error.
  public func urlSession(
    _ session: URLSession,
    task: URLSessionTask,
    didCompleteWithError error: Error?
  ) {
    stateQueue.async {
      let tid = task.taskIdentifier
      self.redirectCounts.removeValue(forKey: tid)

      // 1. 探测结束 / Probe completed
      if let probe = self.activeProbes.removeValue(forKey: tid) {
        self.taskIdToProbeSessionId.removeValue(forKey: probe.taskId)
        self.releaseConnectionPermitLocked()
        self.handleProbeCompletedLocked(probe: probe, error: error)
        return
      }

      // 2. 分片结束 / Chunk completed
      if let ct = self.chunkSessionToContext.removeValue(forKey: tid) {
        ct.context.activeChunkTasks.removeValue(forKey: tid)
        self.releaseConnectionPermitLocked()
        self.handleChunkCompletedLocked(ct: ct, error: error)
        return
      }

      // 3. 单流结束 / Single-stream completed
      guard let transfer = self.activeSingleSessions.removeValue(forKey: tid) else {
        return
      }
      self.taskIdToSingleSessionId.removeValue(forKey: transfer.taskId)
      self.releaseConnectionPermitLocked()
      try? transfer.fileHandle?.synchronize()
      try? transfer.fileHandle?.close()
      transfer.fileHandle = nil

      guard let record = self.tasks[transfer.taskId] else {
        self.activeTaskIds.remove(transfer.taskId)
        self.scheduleQueueLocked()
        return
      }

      if transfer.stoppedIntentionally {
        self.activeTaskIds.remove(transfer.taskId)
        self.scheduleQueueLocked()
        return
      }

      if transfer.insufficientStorage {
        self.failTaskLocked(
          record,
          code: "insufficient_storage",
          message: "Insufficient disk space for download",
          httpStatus: nil,
          recoverable: false
        )
        self.scheduleQueueLocked()
        return
      }

      if let writeErr = transfer.writeError {
        self.failTaskLocked(
          record,
          code: "disk_error",
          message: writeErr,
          httpStatus: nil,
          recoverable: true
        )
        self.scheduleQueueLocked()
        return
      }

      let status = transfer.httpStatusCode
      if status != 0 && !(200...299).contains(status) {
        let recoverable =
          (status == 408 || status == 416 || status == 429 || (500...599).contains(status))
        self.handleRetryOrFailLocked(
          record,
          code: "http_error",
          message: "HTTP \(status)",
          httpStatus: status,
          recoverable: recoverable
        )
        self.scheduleQueueLocked()
        return
      }

      if let err = error {
        self.handleRetryOrFailLocked(
          record,
          code: "network_error",
          message: err.localizedDescription,
          httpStatus: status > 0 ? status : nil,
          recoverable: true
        )
        self.scheduleQueueLocked()
        return
      }

      self.finalizeCompletedFileLocked(record: record)
    }
  }

  /// 根据探测结果路由至分片模式、单流降级或失败处理。
  ///
  /// Routes the task after probe completion into multipart download, single-stream fallback, or failure.
  ///
  /// - Parameters:
  ///   - probe: 已完成的探测对象 / Completed [ActiveProbeTransfer].
  ///   - error: 可选错误 / Optional error.
  private func handleProbeCompletedLocked(probe: ActiveProbeTransfer, error: Error?) {
    guard let record = tasks[probe.taskId], record.status == "running" else {
      scheduleQueueLocked()
      return
    }

    if probe.isHeadProbe {
      if probe.headSupportedRange && probe.resolvedTotalBytes > 0 {
        let planned = Self.planChunks(totalBytes: probe.resolvedTotalBytes, config: probe.mp)
        if probe.resolvedTotalBytes >= probe.mp.minFileSizeBytes && planned.count >= 2 {
          record.mimeType = probe.mimeType ?? record.mimeType
          let state = SidecarMetadata(
            version: 1,
            url: record.url,
            totalBytes: probe.resolvedTotalBytes,
            eTag: probe.eTag,
            lastModified: probe.lastModified,
            chunks: planned
          )
          startMultipartLocked(
            record: record,
            mp: probe.mp,
            state: state,
            allowResetOnChange: probe.allowResetOnChange
          )
          return
        } else {
          startSingleStreamLocked(record: record, requestURL: probe.requestURL)
          return
        }
      }

      let status = probe.httpStatusCode
      let shouldFallbackToRangeGet =
        probe.mp.probeStrategy == "headFirst"
        && (status == 405 || status == 501 || status == 403 || (200...299).contains(status))
      if shouldFallbackToRangeGet {
        startProbeLocked(
          record: record,
          requestURL: probe.requestURL,
          mp: probe.mp,
          isHeadProbe: false,
          allowResetOnChange: probe.allowResetOnChange
        )
        return
      }

      if probe.mp.probeStrategy == "headOnly" {
        if probe.mp.fallbackToSingleStream {
          startSingleStreamLocked(record: record, requestURL: probe.requestURL)
        } else {
          failTaskLocked(
            record,
            code: "multipart_not_supported",
            message: "Server HEAD probe does not support multipart ranges",
            httpStatus: status > 0 ? status : nil,
            recoverable: false
          )
          scheduleQueueLocked()
        }
        return
      }

      if status != 0 && !(200...299).contains(status) {
        let recoverable = (status == 408 || status == 429 || (500...599).contains(status))
        handleRetryOrFailLocked(
          record,
          code: "http_error",
          message: "HTTP \(status)",
          httpStatus: status,
          recoverable: recoverable
        )
        scheduleQueueLocked()
        return
      }

      handleRetryOrFailLocked(
        record,
        code: "network_error",
        message: error?.localizedDescription ?? "HEAD probe failed",
        httpStatus: nil,
        recoverable: true
      )
      scheduleQueueLocked()
      return
    }

    // rangeGet 探测完成 / rangeGet probe finished
    if probe.rangeGetSupported {
      if probe.resolvedTotalBytes <= 0 {
        if probe.mp.fallbackToSingleStream {
          startSingleStreamLocked(record: record, requestURL: probe.requestURL)
        } else {
          failTaskLocked(
            record,
            code: "multipart_not_supported",
            message: "Server returned 206 without known total length",
            httpStatus: 206,
            recoverable: false
          )
          scheduleQueueLocked()
        }
        return
      }
      let planned = Self.planChunks(totalBytes: probe.resolvedTotalBytes, config: probe.mp)
      if probe.resolvedTotalBytes >= probe.mp.minFileSizeBytes && planned.count >= 2 {
        record.mimeType = probe.mimeType ?? record.mimeType
        let state = SidecarMetadata(
          version: 1,
          url: record.url,
          totalBytes: probe.resolvedTotalBytes,
          eTag: probe.eTag,
          lastModified: probe.lastModified,
          chunks: planned
        )
        startMultipartLocked(
          record: record,
          mp: probe.mp,
          state: state,
          allowResetOnChange: probe.allowResetOnChange
        )
      } else {
        startSingleStreamLocked(record: record, requestURL: probe.requestURL)
      }
      return
    }

    if probe.rangeGetFailedUnsupported {
      failTaskLocked(
        record,
        code: "multipart_not_supported",
        message: "Server ignored Range header and returned HTTP 200",
        httpStatus: 200,
        recoverable: false
      )
      scheduleQueueLocked()
      return
    }

    let status = probe.httpStatusCode
    if status == 416 {
      if probe.mp.fallbackToSingleStream {
        startSingleStreamLocked(record: record, requestURL: probe.requestURL)
      } else {
        failTaskLocked(
          record,
          code: "multipart_not_supported",
          message: "HTTP 416 Range Not Satisfiable",
          httpStatus: 416,
          recoverable: false
        )
        scheduleQueueLocked()
      }
      return
    }

    if status != 0 && !(200...299).contains(status) {
      let recoverable = (status == 408 || status == 429 || (500...599).contains(status))
      handleRetryOrFailLocked(
        record,
        code: "http_error",
        message: "HTTP \(status)",
        httpStatus: status,
        recoverable: recoverable
      )
      scheduleQueueLocked()
      return
    }

    if let err = error {
      handleRetryOrFailLocked(
        record,
        code: "network_error",
        message: err.localizedDescription,
        httpStatus: nil,
        recoverable: true
      )
      scheduleQueueLocked()
    }
  }

  /// 处理单个分片传输结束：判定完成、指数退避重试、远端变更重置或触发最终校验。
  ///
  /// Handles completion of a single chunk transfer: completion check, per-chunk exponential backoff,
  /// remote file change reset, or final file verification.
  ///
  /// - Parameters:
  ///   - ct: 结束的分片传输对象 / Completed [ActiveChunkTransfer].
  ///   - error: 可选传输错误 / Optional error.
  private func handleChunkCompletedLocked(ct: ActiveChunkTransfer, error: Error?) {
    let ctx = ct.context
    guard let record = tasks[ctx.taskId] else {
      scheduleQueueLocked()
      return
    }

    if ct.stoppedIntentionally || ctx.aborted {
      if ctx.activeChunkTasks.isEmpty && activeMultipartContexts[ctx.taskId] == nil {
        ctx.writer.close()
      }
      return
    }

    if ct.remoteChanged {
      abortMultipartForRemoteChangeLocked(ctx: ctx, record: record)
      return
    }

    var chunkSucceeded = false
    var retryable = true
    var errCode = "network_error"
    var errMsg = error?.localizedDescription ?? "Chunk \(ct.chunk.index) failed"
    let httpStatus: Int? = ct.httpStatusCode > 0 ? ct.httpStatusCode : nil

    if let writeErr = ct.writeError {
      retryable = false
      errCode = "disk_error"
      errMsg = writeErr
    } else if ct.rangeNotSupported {
      retryable = false
      errCode = "range_not_supported"
      errMsg = "Chunk \(ct.chunk.index) Content-Range mismatch"
    } else if ct.httpStatusCode != 0 && ct.httpStatusCode != 206 {
      let st = ct.httpStatusCode
      retryable = (st == 408 || st == 429 || (500...599).contains(st))
      errCode = "http_error"
      errMsg = "Chunk \(ct.chunk.index) HTTP \(st)"
    } else if error == nil && ct.chunk.downloadedBytes >= ct.chunk.totalBytes {
      chunkSucceeded = true
    } else if error == nil {
      // 流提前 EOF，继续从断点重试 / Premature EOF; retry from offset
      retryable = true
      errCode = "network_error"
      errMsg = "Chunk \(ct.chunk.index) premature EOF (\(ct.chunk.downloadedBytes)/\(ct.chunk.totalBytes))"
    }

    if chunkSucceeded {
      ct.chunk.status = "completed"
      Self.writeSidecarMetadata(savePath: ctx.savePath, metadata: ctx.state)
      record.downloadedBytes = ctx.totalDownloaded
      record.chunks = ctx.state.chunks.map { $0.copy() }
      record.activeChunkCount = ctx.activeChunkTasks.count

      if !ctx.pendingChunkIndices.isEmpty {
        dispatchNextChunksLocked(ctx: ctx)
      } else if ctx.activeChunkTasks.isEmpty && ctx.state.chunks.allSatisfy({ $0.isCompleted }) {
        activeMultipartContexts.removeValue(forKey: ctx.taskId)
        ctx.writer.close()
        finalizeCompletedFileLocked(record: record)
      }
      return
    }

    if retryable && ct.chunk.retryCount < ctx.mp.chunkMaxRetries {
      ct.chunk.retryCount += 1
      ct.chunk.status = "pending"
      Self.writeSidecarMetadata(savePath: ctx.savePath, metadata: ctx.state)
      let shift = min(ct.chunk.retryCount - 1, 10)
      let delayMs = min(ctx.mp.retryMaxDelayMs, ctx.mp.retryBaseDelayMs * Int64(1 << shift))
      let delaySec = Double(delayMs) / 1000.0
      stateQueue.asyncAfter(deadline: .now() + delaySec) { [weak self] in
        guard let self = self,
          let activeCtx = self.activeMultipartContexts[ctx.taskId],
          activeCtx === ctx,
          !activeCtx.aborted
        else { return }
        activeCtx.pendingChunkIndices.insert(ct.chunk.index, at: 0)
        self.dispatchNextChunksLocked(ctx: activeCtx)
      }
      return
    }

    // 分片彻底失败：中止同任务其余分片并上报任务失败或任务级重试
    ct.chunk.status = "failed"
    stopActiveTransfersLocked(taskId: ctx.taskId, flushMeta: true)
    handleRetryOrFailLocked(
      record,
      code: errCode,
      message: errMsg,
      httpStatus: httpStatus,
      recoverable: retryable
    )
    scheduleQueueLocked()
  }

  /// 检测到远端文件 ETag/Last-Modified 变更时，清理旧断点并自动重置重新下载一次。
  ///
  /// Aborts active chunks when a remote validator change is detected and restarts the download once.
  ///
  /// - Parameters:
  ///   - ctx: 当前分片上下文 / Active [MultipartSessionContext].
  ///   - record: 目标任务记录 / Target [TaskRecord].
  private func abortMultipartForRemoteChangeLocked(
    ctx: MultipartSessionContext,
    record: TaskRecord
  ) {
    stopActiveTransfersLocked(taskId: ctx.taskId, flushMeta: false)
    try? FileManager.default.removeItem(atPath: record.savePath + ".part")
    Self.deleteSidecarFiles(savePath: record.savePath)
    record.downloadedBytes = 0
    record.progress = 0.0
    record.eTag = nil
    record.lastModified = nil
    record.isMultipart = false
    record.chunkCount = 1
    record.activeChunkCount = 0
    record.chunks = []

    if ctx.allowResetOnChange, let requestURL = URL(string: record.url) {
      activeTaskIds.insert(record.taskId)
      _ = nextGenerationLocked(for: record.taskId)
      let useHead = (ctx.mp.probeStrategy == "headFirst" || ctx.mp.probeStrategy == "headOnly")
      startProbeLocked(
        record: record,
        requestURL: requestURL,
        mp: ctx.mp,
        isHeadProbe: useHead,
        allowResetOnChange: false
      )
      return
    }

    failTaskLocked(
      record,
      code: "etag_mismatch",
      message: "Remote file changed during multipart download",
      httpStatus: nil,
      recoverable: false
    )
    scheduleQueueLocked()
  }

  /// 在后台 `utility` 队列完成大文件校验和计算，校验通过后重命名 `.part` 并清理 `.part.meta`。
  ///
  /// Verifies optional file size and checksum on a background utility queue, moves `.part` to final
  /// destination, removes sidecar metadata, and marks the task completed.
  ///
  /// - Parameter record: 已下载完毕的任务记录 / Completed [TaskRecord].
  private func finalizeCompletedFileLocked(record: TaskRecord) {
    let taskId = record.taskId
    let generation = taskGenerations[taskId] ?? 0
    let partURL = URL(fileURLWithPath: record.savePath + ".part")
    let destURL = URL(fileURLWithPath: record.savePath)
    let expectedChecksum = record.expectedChecksum
    let checksumAlgorithm = record.checksumAlgorithm
    let expectedFileSize = record.expectedFileSize

    checksumQueue.async { [weak self] in
      guard let self = self else { return }
      let checkStillRunning: () -> Bool = {
        var valid = false
        self.stateQueue.sync {
          valid = (self.tasks[taskId]?.status == "running" && self.taskGenerations[taskId] == generation)
        }
        return valid
      }

      if !checkStillRunning() { return }
      let partSize = Self.fileSize(atPath: partURL.path)
      if let expSize = expectedFileSize, expSize > 0, partSize != expSize {
        if !checkStillRunning() { return }
        try? FileManager.default.removeItem(at: partURL)
        Self.deleteSidecarFiles(savePath: destURL.path)
        self.stateQueue.async {
          if let current = self.tasks[taskId], current.status == "running", self.taskGenerations[taskId] == generation {
            self.failTaskLocked(
              current,
              code: "size_mismatch",
              message: "File size mismatch: expected \(expSize), got \(partSize)",
              httpStatus: nil,
              recoverable: false
            )
          }
          self.scheduleQueueLocked()
        }
        return
      }

      var computedHash: String? = nil
      if let expected = expectedChecksum, !expected.isEmpty {
        computedHash = Self.computeChecksum(fileURL: partURL, algorithm: checksumAlgorithm)
        if !checkStillRunning() { return }
        if computedHash?.lowercased() != expected.lowercased() {
          try? FileManager.default.removeItem(at: partURL)
          Self.deleteSidecarFiles(savePath: destURL.path)
          self.stateQueue.async {
            if let current = self.tasks[taskId], current.status == "running", self.taskGenerations[taskId] == generation {
              current.computedChecksum = computedHash
              self.failTaskLocked(
                current,
                code: "checksum_mismatch",
                message: "Checksum mismatch: expected \(expected), got \(computedHash ?? "nil")",
                httpStatus: nil,
                recoverable: false
              )
            }
            self.scheduleQueueLocked()
          }
          return
        }
      }

      if !checkStillRunning() { return }
      do {
        if FileManager.default.fileExists(atPath: destURL.path) {
          try FileManager.default.removeItem(at: destURL)
        }
        try FileManager.default.moveItem(at: partURL, to: destURL)
        Self.deleteSidecarFiles(savePath: destURL.path)
      } catch {
        self.stateQueue.async {
          if let current = self.tasks[taskId], current.status == "running", self.taskGenerations[taskId] == generation {
            self.failTaskLocked(
              current,
              code: "disk_error",
              message: error.localizedDescription,
              httpStatus: nil,
              recoverable: false
            )
          }
          self.scheduleQueueLocked()
        }
        return
      }

      let finalSize = Self.fileSize(atPath: destURL.path)
      self.stateQueue.async {
        guard let current = self.tasks[taskId],
          current.status == "running",
          self.taskGenerations[taskId] == generation
        else {
          if self.canceledDeletePartialTaskIds.remove(taskId) != nil || self.tasks[taskId] == nil {
            try? FileManager.default.removeItem(at: destURL)
          }
          if self.taskGenerations[taskId] == generation {
            self.activeTaskIds.remove(taskId)
          }
          self.scheduleQueueLocked()
          return
        }
        self.activeTaskIds.remove(taskId)
        let now = Self.nowMs()
        current.downloadedBytes = finalSize
        if current.totalBytes <= 0 {
          current.totalBytes = finalSize
        }
        current.progress = 1.0
        current.bytesPerSecond = 0.0
        current.estimatedRemainingMs = 0
        current.activeChunkCount = 0
        for chunk in current.chunks {
          chunk.downloadedBytes = chunk.totalBytes
          chunk.status = "completed"
        }
        current.computedChecksum = computedHash
        current.status = "completed"
        current.error = nil
        current.updatedAtMs = now
        current.completedAtMs = now

        self.persistTasksLocked()
        self.emitTaskUpdate(current)
        self.postNotificationIfNeeded(for: current)
        self.scheduleQueueLocked()
      }
    }
  }

  /// 根据可恢复性与最大重试次数决定延迟重试或标记失败。
  ///
  /// Retries a failed task with exponential backoff if recoverable and retries remain, otherwise fails it.
  ///
  /// - Parameters:
  ///   - record: 任务记录 / Target [TaskRecord].
  ///   - code: 错误码 / Error code.
  ///   - message: 错误描述 / Error message.
  ///   - httpStatus: 可选 HTTP 状态码 / Optional HTTP status code.
  ///   - recoverable: 是否可恢复 / Whether error is recoverable.
  private func handleRetryOrFailLocked(
    _ record: TaskRecord,
    code: String,
    message: String,
    httpStatus: Int?,
    recoverable: Bool
  ) {
    if recoverable && record.retryCount < record.maxRetries {
      activeTaskIds.remove(record.taskId)
      _ = nextGenerationLocked(for: record.taskId)
      record.retryCount += 1
      record.status = "queued"
      record.activeChunkCount = 0
      record.updatedAtMs = Self.nowMs()
      emitTaskUpdate(record)
      updateBackgroundKeepAliveLocked()
      let baseMs = record.retryBaseDelayMs ?? (record.multipartConfig ?? multipartConfig).retryBaseDelayMs
      let maxMs = (record.multipartConfig ?? multipartConfig).retryMaxDelayMs
      let delayMs = min(maxMs, baseMs * Int64(1 << min(record.retryCount - 1, 10)))
      stateQueue.asyncAfter(deadline: .now() + Double(delayMs) / 1000.0) { [weak self] in
        self?.scheduleQueueLocked()
      }
      return
    }
    failTaskLocked(
      record,
      code: code,
      message: message,
      httpStatus: httpStatus,
      recoverable: recoverable
    )
  }

  /// 将任务置为失败状态并持久化、推送事件及通知。
  ///
  /// Marks [record] as failed, persists, emits update, and posts a notification.
  ///
  /// - Parameters:
  ///   - record: 任务记录 / Target [TaskRecord].
  ///   - code: 错误码 / Machine-readable error code.
  ///   - message: 错误信息 / Diagnostic message.
  ///   - httpStatus: 可选 HTTP 状态码 / Optional HTTP status code.
  ///   - recoverable: 是否可恢复 / Recoverability flag.
  private func failTaskLocked(
    _ record: TaskRecord,
    code: String,
    message: String,
    httpStatus: Int?,
    recoverable: Bool
  ) {
    activeTaskIds.remove(record.taskId)
    _ = nextGenerationLocked(for: record.taskId)
    record.status = "failed"
    record.bytesPerSecond = 0.0
    record.estimatedRemainingMs = -1
    record.activeChunkCount = 0
    record.error = ErrorRecord(
      code: code,
      message: message,
      httpStatusCode: httpStatus,
      isRecoverable: recoverable
    )
    record.updatedAtMs = Self.nowMs()
    persistTasksLocked()
    emitTaskUpdate(record)
    postNotificationIfNeeded(for: record)
    updateBackgroundKeepAliveLocked()
  }

  /// 在主线程向 Flutter 推送任务最新快照。
  ///
  /// Dispatches a task snapshot to Flutter on the main thread.
  ///
  /// - Parameter record: 任务记录 / [TaskRecord] to emit.
  private func emitTaskUpdate(_ record: TaskRecord) {
    let map = record.toMap()
    DispatchQueue.main.async { [weak self] in
      self?.eventSink?(map)
    }
  }

  // MARK: - Background Keep-Alive & Notifications

  /// 根据活跃任务数量申请或结束 iOS 后台任务保活断言。
  ///
  /// Begins or ends an iOS `UIBackgroundTaskIdentifier` assertion based on active task count.
  private func updateBackgroundKeepAliveLocked() {
    let hasActive = activeTaskCountLocked() > 0
    DispatchQueue.main.async {
      if hasActive && self.backgroundTaskId == .invalid {
        self.backgroundTaskId = UIApplication.shared.beginBackgroundTask(
          withName: "XueHuaBackgroundDownloads"
        ) {
          UIApplication.shared.endBackgroundTask(self.backgroundTaskId)
          self.backgroundTaskId = .invalid
        }
      } else if !hasActive && self.backgroundTaskId != .invalid {
        UIApplication.shared.endBackgroundTask(self.backgroundTaskId)
        self.backgroundTaskId = .invalid
      }
    }
  }

  /// 按需投递任务完成或失败的系统本地通知。
  ///
  /// Posts a local notification when a task completes or fails if notifications are enabled.
  ///
  /// - Parameter record: 任务记录 / Target [TaskRecord].
  private func postNotificationIfNeeded(for record: TaskRecord) {
    guard enableNotifications && record.notificationConfig.enabled else { return }
    let content = UNMutableNotificationContent()
    content.title =
      (record.notificationConfig.title?.isEmpty == false)
      ? record.notificationConfig.title!
      : record.fileName

    switch record.status {
    case "completed":
      let tpl = record.notificationConfig.completedBody ?? "Download complete: {fileName}"
      content.body = tpl.replacingOccurrences(of: "{fileName}", with: record.fileName)
      content.sound = .default
    case "failed":
      let tpl = record.notificationConfig.failedBody ?? "Download failed: {fileName}"
      content.body = tpl.replacingOccurrences(of: "{fileName}", with: record.fileName)
    default:
      return
    }

    let request = UNNotificationRequest(
      identifier: "xue_hua_dl_\(record.taskId)",
      content: content,
      trigger: nil
    )
    UNUserNotificationCenter.current().add(request, withCompletionHandler: nil)
  }

  // MARK: - Persistence & Sidecar Metadata

  /// 返回主任务队列 JSON 持久化文件路径。
  ///
  /// Returns the URL of the persisted `tasks.json` file.
  ///
  /// - Returns: 持久化文件 URL / Persistence file URL.
  private static func persistenceFileURL() -> URL {
    let base =
      FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
      ?? FileManager.default.temporaryDirectory
    let dir = base.appendingPathComponent("xue_hua_background_downloader", isDirectory: true)
    try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    return dir.appendingPathComponent("tasks.json")
  }

  /// 原子写入分片元数据 Sidecar 文件（`<savePath>.part.meta`）。
  ///
  /// Atomically writes multipart sidecar metadata to `<savePath>.part.meta`.
  ///
  /// - Parameters:
  ///   - savePath: 目标文件绝对路径 / Target file path.
  ///   - metadata: 分片元数据 / [SidecarMetadata] to write.
  private static func writeSidecarMetadata(savePath: String, metadata: SidecarMetadata) {
    let dict = metadata.toMap()
    guard JSONSerialization.isValidJSONObject(dict),
      let data = try? JSONSerialization.data(withJSONObject: dict, options: [])
    else { return }
    let metaURL = URL(fileURLWithPath: savePath + ".part.meta")
    try? data.write(to: metaURL, options: .atomic)
  }

  /// 读取并解析 `<savePath>.part.meta` 分片元数据。
  ///
  /// Reads and parses `<savePath>.part.meta` if present.
  ///
  /// - Parameter savePath: 目标文件绝对路径 / Target file path.
  /// - Returns: 解析后的 [SidecarMetadata]，不存在或损坏时返回 `nil` / Parsed metadata or `nil`.
  private static func readSidecarMetadata(savePath: String) -> SidecarMetadata? {
    let metaURL = URL(fileURLWithPath: savePath + ".part.meta")
    guard let data = try? Data(contentsOf: metaURL),
      let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any]
    else { return nil }
    return SidecarMetadata(from: obj)
  }

  /// 删除指定路径对应的 `.part.meta` 与 `.part.meta.tmp` 文件。
  ///
  /// Deletes `.part.meta` and `.part.meta.tmp` files for [savePath].
  ///
  /// - Parameter savePath: 目标文件绝对路径 / Target file path.
  private static func deleteSidecarFiles(savePath: String) {
    try? FileManager.default.removeItem(atPath: savePath + ".part.meta")
    try? FileManager.default.removeItem(atPath: savePath + ".part.meta.tmp")
  }

  /// 同步磁盘进度到任务记录（严格优先汇总 `.part.meta` 分片进度，避免预分配进度虚高）。
  ///
  /// Synchronizes `downloadedBytes` and `progress` from disk, strictly summing chunk bytes
  /// from `.part.meta` when valid rather than using preallocated `.part` file size.
  ///
  /// - Parameter record: 任务记录 / Target [TaskRecord].
  private func syncDownloadedBytesFromDiskLocked(_ record: TaskRecord) {
    let partPath = record.savePath + ".part"
    guard FileManager.default.fileExists(atPath: partPath) else {
      record.downloadedBytes = 0
      record.progress = 0.0
      record.eTag = nil
      record.lastModified = nil
      record.isMultipart = false
      record.chunkCount = 1
      record.chunks = []
      Self.deleteSidecarFiles(savePath: record.savePath)
      return
    }
    let metaPath = record.savePath + ".part.meta"
    if FileManager.default.fileExists(atPath: metaPath) {
      if let sidecar = Self.readSidecarMetadata(savePath: record.savePath),
        sidecar.isValid(for: record.url)
      {
        let sum = sidecar.chunks.reduce(Int64(0)) { $0 + $1.downloadedBytes }
        record.isMultipart = true
        record.chunkCount = sidecar.chunks.count
        record.totalBytes = sidecar.totalBytes
        record.downloadedBytes = sum
        record.chunks = sidecar.chunks.map { c in
          let copy = c.copy()
          if copy.status == "running" { copy.status = "paused" }
          return copy
        }
        if sidecar.totalBytes > 0 {
          record.progress = min(1.0, max(0.0, Double(sum) / Double(sidecar.totalBytes)))
        }
        return
      }
      // Sidecar 损坏或 URL 失配：严禁回退读取预分配 .part 大小，直接清理
      try? FileManager.default.removeItem(atPath: partPath)
      Self.deleteSidecarFiles(savePath: record.savePath)
      record.downloadedBytes = 0
      record.progress = 0.0
      record.eTag = nil
      record.lastModified = nil
      record.isMultipart = false
      record.chunkCount = 1
      record.chunks = []
      return
    }
    record.downloadedBytes = Self.fileSize(atPath: partPath)
    if record.totalBytes > 0 {
      record.progress = min(
        1.0,
        max(0.0, Double(record.downloadedBytes) / Double(record.totalBytes))
      )
    }
  }

  /// 原子持久化全部任务到 `tasks.json`。
  ///
  /// Atomically persists all tasks to `tasks.json`.
  private func persistTasksLocked() {
    let array = tasks.values.map { $0.toMap() }
    guard JSONSerialization.isValidJSONObject(array),
      let data = try? JSONSerialization.data(withJSONObject: array, options: [])
    else {
      return
    }
    try? data.write(to: Self.persistenceFileURL(), options: .atomic)
  }

  /// 启动时从 `tasks.json` 恢复任务列表并将中断任务/分片置为 `paused`。
  ///
  /// Restores persisted tasks on startup and transitions interrupted running tasks/chunks to `paused`.
  private func loadPersistedTasks() {
    let url = Self.persistenceFileURL()
    guard let data = try? Data(contentsOf: url),
      let array = try? JSONSerialization.jsonObject(with: data) as? [[String: Any]]
    else {
      return
    }
    for item in array {
      let record = TaskRecord(from: item)
      if record.status == "running" || record.status == "queued" {
        record.status = autoResumeOnStartup ? "queued" : "paused"
        record.bytesPerSecond = 0.0
        record.estimatedRemainingMs = -1
        record.activeChunkCount = 0
      }
      if record.status != "completed" {
        syncDownloadedBytesFromDiskLocked(record)
      }
      tasks[record.taskId] = record
    }
  }

  // MARK: - Helpers

  /// 规划分片字节区间列表（零 Off-By-One 错误）。
  ///
  /// Plans contiguous byte ranges for a multipart download task.
  ///
  /// - Parameters:
  ///   - totalBytes: 文件总字节数 / Total file size in bytes.
  ///   - config: 生效的分片下载配置 / Effective multipart download configuration.
  /// - Returns: 按序号递增的分片记录列表 / Ordered list of planned chunk records.
  private static func planChunks(
    totalBytes: Int64,
    config: MultipartConfigRecord
  ) -> [ChunkRecord] {
    guard totalBytes > 0 else { return [] }
    let chunkCount: Int
    if config.maxChunkSizeBytes > 0 {
      let effectiveMinChunk = max(Int64(1), config.minChunkSizeBytes)
      let chunkSize = max(effectiveMinChunk, config.maxChunkSizeBytes)
      let count64 = (totalBytes + chunkSize - 1) / chunkSize
      chunkCount = Int(min(Int64(1024), max(Int64(1), count64)))
    } else {
      let effectiveMinChunk: Int64
      if config.minFileSizeBytes > 0 && config.minFileSizeBytes < config.minChunkSizeBytes {
        effectiveMinChunk = max(Int64(1), config.minFileSizeBytes / Int64(config.threadsPerTask))
      } else {
        effectiveMinChunk = max(Int64(1), config.minChunkSizeBytes)
      }
      let maxBySize = max(Int64(1), totalBytes / effectiveMinChunk)
      chunkCount = Int(min(Int64(16), max(Int64(1), min(Int64(config.threadsPerTask), maxBySize))))
    }

    let baseSize = totalBytes / Int64(chunkCount)
    let remainder = totalBytes % Int64(chunkCount)
    var chunks: [ChunkRecord] = []
    chunks.reserveCapacity(chunkCount)
    var offset: Int64 = 0
    for i in 0..<chunkCount {
      let size = baseSize + (Int64(i) < remainder ? 1 : 0)
      let end = offset + size - 1
      chunks.append(
        ChunkRecord(
          index: i,
          startByte: offset,
          endByte: end,
          downloadedBytes: 0,
          status: "pending",
          retryCount: 0
        )
      )
      offset = end + 1
    }
    return chunks
  }

  /// 从 `Content-Range` 响应头解析总文件长度。
  ///
  /// Parses total byte length from an HTTP `Content-Range` header.
  ///
  /// - Parameter header: `Content-Range` 响应头字符串 / `Content-Range` header value.
  /// - Returns: 总字节数，未知时返回 `-1` / Total bytes, or `-1` if unknown.
  private static func parseTotalFromContentRange(_ header: String?) -> Int64 {
    guard let header = header, let slash = header.lastIndex(of: "/") else { return -1 }
    let suffix = header[header.index(after: slash)...].trimmingCharacters(in: .whitespaces)
    if suffix == "*" { return -1 }
    return Int64(suffix) ?? -1
  }

  /// 解析完整 `Content-Range` 响应头（格式 `bytes <start>-<end>/<total>`）。
  ///
  /// Parses a full `Content-Range` header (`bytes <start>-<end>/<total>`).
  ///
  /// - Parameter header: `Content-Range` 响应头值 / `Content-Range` header value.
  /// - Returns: `(start, end, total)` 元组，格式无效时返回 `nil` / Tuple of `(start, end, total)`, or `nil`.
  private static func parseContentRange(_ header: String?) -> (start: Int64, end: Int64, total: Int64)? {
    guard let raw = header?.trimmingCharacters(in: .whitespacesAndNewlines) else { return nil }
    guard raw.lowercased().hasPrefix("bytes ") else { return nil }
    let rest = raw.dropFirst(6).trimmingCharacters(in: .whitespaces)
    guard let slash = rest.firstIndex(of: "/") else { return nil }
    let rangePart = rest[..<slash].trimmingCharacters(in: .whitespaces)
    let totalPart = rest[rest.index(after: slash)...].trimmingCharacters(in: .whitespaces)
    guard let dash = rangePart.firstIndex(of: "-") else { return nil }
    guard let start = Int64(rangePart[..<dash].trimmingCharacters(in: .whitespaces)),
      let end = Int64(rangePart[rangePart.index(after: dash)...].trimmingCharacters(in: .whitespaces)),
      start >= 0, end >= start
    else { return nil }
    let total: Int64
    if totalPart == "*" {
      total = -1
    } else if let parsedTotal = Int64(totalPart) {
      total = parsedTotal
    } else {
      return nil
    }
    return (start, end, total)
  }

  /// 检查目标卷的可用磁盘空间是否满足需求。
  ///
  /// Checks whether the volume containing [directoryPath] has at least [requiredBytes] free.
  ///
  /// - Parameters:
  ///   - directoryPath: 目标目录路径 / Destination directory path.
  ///   - requiredBytes: 所需新增字节数 / Additional bytes required.
  /// - Returns: 空间充足返回 `true` / `true` if available capacity is sufficient.
  private static func hasEnoughDiskSpace(directoryPath: String, requiredBytes: Int64) -> Bool {
    guard requiredBytes > 0 else { return true }
    let url = URL(fileURLWithPath: directoryPath, isDirectory: true)
    if let values = try? url.resourceValues(forKeys: [
      .volumeAvailableCapacityForImportantUsageKey,
      .volumeAvailableCapacityKey,
    ]) {
      if let important = values.volumeAvailableCapacityForImportantUsage {
        return important >= requiredBytes
      }
      if let normal = values.volumeAvailableCapacity {
        return Int64(normal) >= requiredBytes
      }
    }
    return true
  }

  /// 获取指定路径文件的当前字节大小，不存在时返回 `0`。
  ///
  /// Returns the size in bytes of the file at [path], or `0` if absent.
  ///
  /// - Parameter path: 文件路径 / File path.
  /// - Returns: 文件大小（字节） / File size in bytes.
  private static func fileSize(atPath path: String) -> Int64 {
    guard let attrs = try? FileManager.default.attributesOfItem(atPath: path),
      let size = attrs[.size] as? NSNumber
    else { return 0 }
    return size.int64Value
  }

  /// 获取 iOS 默认下载目录（`Documents/Downloads`）。
  ///
  /// Resolves the default iOS download directory (`Documents/Downloads`).
  ///
  /// - Returns: 默认下载目录 URL / Default download directory URL.
  private static func defaultDownloadDirectory() -> URL {
    let docs =
      FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first
      ?? FileManager.default.temporaryDirectory
    let dir = docs.appendingPathComponent("Downloads", isDirectory: true)
    try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    return dir
  }

  /// 清理文件名中的非法字符。
  ///
  /// Sanitizes a filename by replacing illegal path characters.
  ///
  /// - Parameter name: 原始文件名 / Raw filename.
  /// - Returns: 清理后的安全文件名 / Sanitized filename.
  private static func sanitizeFileName(_ name: String) -> String {
    let invalid = CharacterSet(charactersIn: "\\/:*?\"<>|")
    let cleaned = name.components(separatedBy: invalid).joined(separator: "_")
      .trimmingCharacters(in: .whitespacesAndNewlines)
    return cleaned.isEmpty ? "download_\(nowMs()).bin" : cleaned
  }

  /// 从 URL 推断安全文件名。
  ///
  /// Infers a sanitized filename from [urlString].
  ///
  /// - Parameter urlString: 源 URL 字符串 / Source URL string.
  /// - Returns: 推断文件名 / Inferred filename.
  private static func inferFileName(from urlString: String) -> String {
    if let url = URL(string: urlString) {
      let last = url.lastPathComponent
      if !last.isEmpty && last != "/" {
        return sanitizeFileName(last)
      }
    }
    return "download_\(nowMs()).bin"
  }

  /// 按冲突策略解析目标文件路径（`uniqueName` 避开 `.part` 与 `.part.meta`）。
  ///
  /// Resolves the destination URL according to [conflictResolution], avoiding existing
  /// `.part` and `.part.meta` files when generating unique names.
  ///
  /// - Parameters:
  ///   - dir: 目标目录 / Target directory.
  ///   - fileName: 期望文件名 / Desired filename.
  ///   - conflictResolution: 冲突策略 / Conflict resolution mode.
  /// - Returns: 解析后的目标文件 URL / Resolved destination URL.
  private static func resolveDestinationURL(
    dir: URL,
    fileName: String,
    conflictResolution: String
  ) -> URL {
    let initial = dir.appendingPathComponent(fileName)
    if conflictResolution != "uniqueName"
      || !FileManager.default.fileExists(atPath: initial.path)
    {
      return initial
    }
    let ext = initial.pathExtension
    let base = initial.deletingPathExtension().lastPathComponent
    var counter = 1
    while true {
      let candidateName = ext.isEmpty ? "\(base) (\(counter))" : "\(base) (\(counter)).\(ext)"
      let candidate = dir.appendingPathComponent(candidateName)
      if !FileManager.default.fileExists(atPath: candidate.path)
        && !FileManager.default.fileExists(atPath: candidate.path + ".part")
        && !FileManager.default.fileExists(atPath: candidate.path + ".part.meta")
      {
        return candidate
      }
      counter += 1
    }
  }

  /// 流式计算文件 MD5 或 SHA-256 十六进制哈希。
  ///
  /// Computes a streaming MD5 or SHA-256 hexadecimal checksum for [fileURL].
  ///
  /// - Parameters:
  ///   - fileURL: 待计算文件 URL / Target file URL.
  ///   - algorithm: 哈希算法名 / Algorithm (`md5` or `sha256`).
  /// - Returns: 小写十六进制哈希字符串，失败返回 `nil` / Lowercase hex digest, or `nil`.
  private static func computeChecksum(fileURL: URL, algorithm: String) -> String? {
    guard let handle = try? FileHandle(forReadingFrom: fileURL) else { return nil }
    defer { try? handle.close() }
    let chunkSize = 64 * 1024
    do {
      if algorithm.lowercased() == "md5" {
        var hasher = Insecure.MD5()
        while true {
          let chunk: Data? = try autoreleasepool {
            try handle.read(upToCount: chunkSize)
          }
          guard let data = chunk, !data.isEmpty else { break }
          hasher.update(data: data)
        }
        return hasher.finalize().map { String(format: "%02x", $0) }.joined()
      } else {
        var hasher = SHA256()
        while true {
          let chunk: Data? = try autoreleasepool {
            try handle.read(upToCount: chunkSize)
          }
          guard let data = chunk, !data.isEmpty else { break }
          hasher.update(data: data)
        }
        return hasher.finalize().map { String(format: "%02x", $0) }.joined()
      }
    } catch {
      return nil
    }
  }

  /// 将优先级字符串映射为数值等级。
  ///
  /// Maps a priority wire string to its numeric rank.
  ///
  /// - Parameter priority: 优先级字符串 / Priority wire string.
  /// - Returns: 数值优先级 / Numeric priority rank.
  private static func priorityLevel(_ priority: String) -> Int {
    switch priority {
    case "critical": return 3
    case "high": return 2
    case "normal": return 1
    default: return 0
    }
  }

  /// 返回当前毫秒级 Unix 时间戳。
  ///
  /// Returns the current Unix epoch timestamp in milliseconds.
  ///
  /// - Returns: 毫秒时间戳 / Epoch timestamp in milliseconds.
  private static func nowMs() -> Int64 {
    Int64(Date().timeIntervalSince1970 * 1000.0)
  }
}

// MARK: - Positional File Writer & Throttle

/// 基于 POSIX `pwrite` 与 `pthread_rwlock_t` 的线程安全随机偏移文件写入器。
///
/// Thread-safe positional file writer using POSIX `pwrite` protected by `pthread_rwlock_t`
/// (concurrent writes hold the read lock; `close()` holds the write lock to prevent `EBADF` races).
private final class PositionalFileWriter {
  private var fd: Int32 = -1
  private var isClosed: Bool = false
  private var rwlock = pthread_rwlock_t()

  /// 以读写模式打开或创建目标文件。
  ///
  /// Opens or creates the file at [path] for positional read/write access.
  ///
  /// - Parameter path: 文件绝对路径 / Absolute file path.
  init?(path: String) {
    let opened = Darwin.open(path, O_RDWR | O_CREAT, S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH)
    if opened < 0 {
      return nil
    }
    self.fd = opened
    pthread_rwlock_init(&rwlock, nil)
  }

  deinit {
    close()
    pthread_rwlock_destroy(&rwlock)
  }

  /// 预分配文件大小至 [totalBytes]。
  ///
  /// Preallocates the underlying file to [totalBytes] via `ftruncate`.
  ///
  /// - Parameter totalBytes: 目标字节长度 / Target file length in bytes.
  /// - Returns: 成功返回 `true` / `true` on success.
  func preallocate(totalBytes: Int64) -> Bool {
    pthread_rwlock_wrlock(&rwlock)
    defer { pthread_rwlock_unlock(&rwlock) }
    guard !isClosed && fd >= 0 else { return false }
    return Darwin.ftruncate(fd, off_t(totalBytes)) == 0
  }

  /// 将 [data] 并发写入到文件的绝对偏移 [offset] 处。
  ///
  /// Writes [data] at absolute [offset] using `pwrite` under a shared read lock.
  ///
  /// - Parameters:
  ///   - data: 待写入字节数据 / Bytes to write.
  ///   - offset: 文件绝对起始偏移 / Absolute byte offset.
  /// - Returns: 全部写入成功返回 `true` / `true` if all bytes were written.
  func write(data: Data, at offset: Int64) -> Bool {
    pthread_rwlock_rdlock(&rwlock)
    defer { pthread_rwlock_unlock(&rwlock) }
    guard !isClosed && fd >= 0 else { return false }
    if data.isEmpty { return true }
    return data.withUnsafeBytes { rawBuf -> Bool in
      guard let basePtr = rawBuf.baseAddress else { return false }
      var writtenTotal = 0
      let totalCount = data.count
      while writtenTotal < totalCount {
        let res = Darwin.pwrite(
          fd,
          basePtr.advanced(by: writtenTotal),
          totalCount - writtenTotal,
          off_t(offset + Int64(writtenTotal))
        )
        if res < 0 {
          if errno == EINTR { continue }
          return false
        }
        writtenTotal += res
      }
      return true
    }
  }

  /// 等待在途写入全部完成后刷新并安全关闭文件描述符。
  ///
  /// Waits for in-flight writes under the write lock, flushes, and closes the file descriptor.
  func close() {
    pthread_rwlock_wrlock(&rwlock)
    defer { pthread_rwlock_unlock(&rwlock) }
    if !isClosed && fd >= 0 {
      _ = Darwin.fsync(fd)
      _ = Darwin.close(fd)
      fd = -1
      isClosed = true
    }
  }
}

/// 非阻塞令牌桶带宽限速器，返回建议挂起时长以配合 `URLSessionDataTask.suspend()` 使用。
///
/// Non-blocking token-bucket bandwidth throttle returning a suspend duration for `URLSessionDataTask`.
private final class TokenBucketThrottle {
  private var bytesPerSecond: Int64
  private var availableTokens: Double
  private var lastRefillTime: TimeInterval

  /// 创建令牌桶限速器。
  ///
  /// Creates a token bucket throttle with [bytesPerSecond] (`0` disables throttling).
  ///
  /// - Parameter bytesPerSecond: 速率上限（字节/秒） / Rate limit in bytes per second.
  init(bytesPerSecond: Int64) {
    self.bytesPerSecond = max(0, bytesPerSecond)
    self.availableTokens = Double(self.bytesPerSecond)
    self.lastRefillTime = ProcessInfo.processInfo.systemUptime
  }

  /// 更新限速阈值（字节/秒）。
  ///
  /// Updates the bandwidth limit in bytes per second.
  ///
  /// - Parameter newRate: 新速率上限 / New rate limit (`0` for unlimited).
  func updateRate(_ newRate: Int64) {
    bytesPerSecond = max(0, newRate)
    availableTokens = Double(bytesPerSecond)
    lastRefillTime = ProcessInfo.processInfo.systemUptime
  }

  /// 消费指定字节数并返回需要暂停的秒数（`0.0` 表示无需限速）。
  ///
  /// Consumes [bytes] tokens and returns the delay in seconds required before resuming reads.
  ///
  /// - Parameter bytes: 本次接收字节数 / Number of bytes received.
  /// - Returns: 需挂起等待的秒数 / Delay in seconds (`0.0` if within budget).
  func consume(bytes: Int64) -> TimeInterval {
    guard bytesPerSecond > 0 && bytes > 0 else { return 0.0 }
    let now = ProcessInfo.processInfo.systemUptime
    let elapsed = max(0.0, now - lastRefillTime)
    lastRefillTime = now
    availableTokens = min(Double(bytesPerSecond), availableTokens + elapsed * Double(bytesPerSecond))
    availableTokens -= Double(bytes)
    if availableTokens < 0.0 {
      return (-availableTokens) / Double(bytesPerSecond)
    }
    return 0.0
  }
}

// MARK: - Internal Records

/// 单流活跃传输状态。
///
/// Active state for a single-stream `URLSessionDataTask`.
private final class ActiveTransfer {
  let taskId: String
  let dataTask: URLSessionDataTask
  let requestedOffset: Int64
  let taskThrottle: TokenBucketThrottle?
  var fileHandle: FileHandle?
  var currentBytes: Int64 = 0
  var lastEmitBytes: Int64 = 0
  var lastEmitMs: Int64 = 0
  var smoothedSpeed: Double = 0.0
  var httpStatusCode: Int = 0
  var stoppedIntentionally: Bool = false
  var writeError: String?
  var insufficientStorage: Bool = false

  /// 创建单流传输状态对象。
  ///
  /// Creates an [ActiveTransfer] tracker.
  ///
  /// - Parameters:
  ///   - taskId: 任务 ID / Task identifier.
  ///   - dataTask: 底层数据任务 / Underlying `URLSessionDataTask`.
  ///   - requestedOffset: 断点续传起始偏移 / Requested resume offset.
  ///   - taskThrottle: 可选单任务限速器 / Optional per-task throttle.
  init(
    taskId: String,
    dataTask: URLSessionDataTask,
    requestedOffset: Int64,
    taskThrottle: TokenBucketThrottle?
  ) {
    self.taskId = taskId
    self.dataTask = dataTask
    self.requestedOffset = requestedOffset
    self.taskThrottle = taskThrottle
  }
}

/// 分片探测阶段活跃传输状态。
///
/// Active state for a multipart probe request (`HEAD` or `GET Range: bytes=0-0`).
private final class ActiveProbeTransfer {
  let taskId: String
  let requestURL: URL
  let dataTask: URLSessionDataTask
  let mp: MultipartConfigRecord
  let isHeadProbe: Bool
  let allowResetOnChange: Bool
  var httpStatusCode: Int = 0
  var resolvedTotalBytes: Int64 = -1
  var eTag: String?
  var lastModified: String?
  var mimeType: String?
  var headSupportedRange: Bool = false
  var rangeGetSupported: Bool = false
  var rangeGetFailedUnsupported: Bool = false
  var stoppedIntentionally: Bool = false

  /// 创建探测传输对象。
  ///
  /// Creates an [ActiveProbeTransfer].
  init(
    taskId: String,
    requestURL: URL,
    dataTask: URLSessionDataTask,
    mp: MultipartConfigRecord,
    isHeadProbe: Bool,
    allowResetOnChange: Bool
  ) {
    self.taskId = taskId
    self.requestURL = requestURL
    self.dataTask = dataTask
    self.mp = mp
    self.isHeadProbe = isHeadProbe
    self.allowResetOnChange = allowResetOnChange
  }
}

/// 单个活跃分片传输状态。
///
/// Active state for an individual chunk `URLSessionDataTask`.
private final class ActiveChunkTransfer {
  let taskId: String
  let context: MultipartSessionContext
  let chunk: ChunkRecord
  let dataTask: URLSessionDataTask
  let requestedStart: Int64
  var httpStatusCode: Int = 0
  var remoteChanged: Bool = false
  var rangeNotSupported: Bool = false
  var stoppedIntentionally: Bool = false
  var writeError: String?

  /// 创建单分片传输对象。
  ///
  /// Creates an [ActiveChunkTransfer].
  ///
  /// - Parameters:
  ///   - taskId: 所属任务 ID / Parent task identifier.
  ///   - context: 所属分片协调上下文 / Owning [MultipartSessionContext].
  ///   - chunk: 目标分片状态记录 / Target [ChunkRecord].
  ///   - dataTask: 底层会话数据任务 / Underlying `URLSessionDataTask`.
  ///   - requestedStart: 本次 Range 请求的期望起始偏移 / Expected start byte offset requested.
  init(
    taskId: String,
    context: MultipartSessionContext,
    chunk: ChunkRecord,
    dataTask: URLSessionDataTask,
    requestedStart: Int64
  ) {
    self.taskId = taskId
    self.context = context
    self.chunk = chunk
    self.dataTask = dataTask
    self.requestedStart = requestedStart
  }
}

/// 单任务多线程分片下载协调上下文。
///
/// Coordinator context managing all concurrent chunks for a single multipart task.
private final class MultipartSessionContext {
  let taskId: String
  let savePath: String
  let mp: MultipartConfigRecord
  let state: SidecarMetadata
  let writer: PositionalFileWriter
  var pendingChunkIndices: [Int]
  let allowResetOnChange: Bool
  let taskThrottle: TokenBucketThrottle?
  var activeChunkTasks: [Int: ActiveChunkTransfer] = [:]
  var pendingPermitCount: Int = 0
  var totalDownloaded: Int64
  var lastEmitBytes: Int64
  var lastEmitMs: Int64
  var lastMetaFlushBytes: Int64
  var lastMetaFlushMs: Int64
  var smoothedSpeed: Double = 0.0
  var aborted: Bool = false

  /// 创建分片会话上下文。
  ///
  /// Creates a [MultipartSessionContext].
  ///
  /// - Parameters:
  ///   - taskId: 任务 ID / Task identifier.
  ///   - savePath: 目标保存路径 / Final save path.
  ///   - mp: 生效的分片配置 / Effective [MultipartConfigRecord].
  ///   - state: 分片元数据状态 / [SidecarMetadata] state.
  ///   - writer: 线程安全定位写入器 / [PositionalFileWriter] instance.
  ///   - pendingChunkIndices: 待派发分片索引队列 / Pending chunk indices.
  ///   - allowResetOnChange: 远端变更时是否允许自动重置 / Whether auto-reset is allowed on remote change.
  ///   - initialDownloaded: 已下载初始字节数 / Initial downloaded byte count.
  ///   - taskThrottle: 可选单任务限速器 / Optional per-task throttle.
  init(
    taskId: String,
    savePath: String,
    mp: MultipartConfigRecord,
    state: SidecarMetadata,
    writer: PositionalFileWriter,
    pendingChunkIndices: [Int],
    allowResetOnChange: Bool,
    initialDownloaded: Int64,
    taskThrottle: TokenBucketThrottle?
  ) {
    self.taskId = taskId
    self.savePath = savePath
    self.mp = mp
    self.state = state
    self.writer = writer
    self.pendingChunkIndices = pendingChunkIndices
    self.allowResetOnChange = allowResetOnChange
    self.totalDownloaded = initialDownloaded
    self.lastEmitBytes = initialDownloaded
    let now = Int64(Date().timeIntervalSince1970 * 1000.0)
    self.lastEmitMs = now
    self.lastMetaFlushBytes = initialDownloaded
    self.lastMetaFlushMs = now
    self.taskThrottle = taskThrottle
  }
}

/// 原生分片下载配置记录（含边界钳位）。
///
/// Native multipart download configuration record with boundary clamping.
private struct MultipartConfigRecord {
  let enabled: Bool
  let threadsPerTask: Int
  let minFileSizeBytes: Int64
  let minChunkSizeBytes: Int64
  let maxChunkSizeBytes: Int64
  let probeStrategy: String
  let chunkMaxRetries: Int
  let retryBaseDelayMs: Int64
  let retryMaxDelayMs: Int64
  let fallbackToSingleStream: Bool
  let validateRangeConsistency: Bool
  let preallocateFile: Bool

  /// 创建默认分片配置（默认开启、3 线程）。
  ///
  /// Creates default multipart configuration (`enabled = true`, `threadsPerTask = 3`).
  init() {
    self.init(from: nil)
  }

  /// 从字典反序列化并钳位分片配置。
  ///
  /// Parses and clamps a [MultipartConfigRecord] from a dictionary.
  ///
  /// - Parameter map: 原始配置字典 / Raw configuration dictionary.
  init(from map: [String: Any]?) {
    let baseDelay = max(Int64(100), (map?["retryBaseDelayMs"] as? NSNumber)?.int64Value ?? 500)
    let maxDelay = max(baseDelay, (map?["retryMaxDelayMs"] as? NSNumber)?.int64Value ?? 5000)
    self.enabled = map?["enabled"] as? Bool ?? true
    self.threadsPerTask = min(16, max(1, map?["threadsPerTask"] as? Int ?? 3))
    self.minFileSizeBytes = max(
      0, (map?["minFileSizeBytes"] as? NSNumber)?.int64Value ?? (2 * 1024 * 1024))
    self.minChunkSizeBytes = max(
      1, (map?["minChunkSizeBytes"] as? NSNumber)?.int64Value ?? (512 * 1024))
    self.maxChunkSizeBytes = max(0, (map?["maxChunkSizeBytes"] as? NSNumber)?.int64Value ?? 0)
    self.probeStrategy = map?["probeStrategy"] as? String ?? "rangeGet"
    self.chunkMaxRetries = max(0, map?["chunkMaxRetries"] as? Int ?? 3)
    self.retryBaseDelayMs = baseDelay
    self.retryMaxDelayMs = maxDelay
    self.fallbackToSingleStream = map?["fallbackToSingleStream"] as? Bool ?? true
    self.validateRangeConsistency = map?["validateRangeConsistency"] as? Bool ?? true
    self.preallocateFile = map?["preallocateFile"] as? Bool ?? true
  }

  /// 序列化为字典。
  ///
  /// Serializes this configuration to a dictionary.
  ///
  /// - Returns: 字典表示 / Dictionary representation.
  func toMap() -> [String: Any] {
    [
      "enabled": enabled,
      "threadsPerTask": threadsPerTask,
      "minFileSizeBytes": minFileSizeBytes,
      "minChunkSizeBytes": minChunkSizeBytes,
      "maxChunkSizeBytes": maxChunkSizeBytes,
      "probeStrategy": probeStrategy,
      "chunkMaxRetries": chunkMaxRetries,
      "retryBaseDelayMs": retryBaseDelayMs,
      "retryMaxDelayMs": retryMaxDelayMs,
      "fallbackToSingleStream": fallbackToSingleStream,
      "validateRangeConsistency": validateRangeConsistency,
      "preallocateFile": preallocateFile,
    ]
  }
}

/// 单个下载分片的状态记录。
///
/// Mutable state record for an individual download chunk.
private final class ChunkRecord {
  let index: Int
  let startByte: Int64
  let endByte: Int64
  var downloadedBytes: Int64
  var status: String
  var retryCount: Int

  /// 分片总字节数 / Total byte length of this chunk.
  var totalBytes: Int64 { endByte >= startByte ? (endByte - startByte + 1) : 0 }

  /// 分片是否已完成 / Whether this chunk is completed.
  var isCompleted: Bool {
    status == "completed" || (totalBytes > 0 && downloadedBytes >= totalBytes)
  }

  /// 创建分片记录。
  ///
  /// Creates a [ChunkRecord].
  init(
    index: Int,
    startByte: Int64,
    endByte: Int64,
    downloadedBytes: Int64,
    status: String,
    retryCount: Int
  ) {
    self.index = index
    self.startByte = startByte
    self.endByte = endByte
    self.downloadedBytes = downloadedBytes
    self.status = status
    self.retryCount = retryCount
  }

  /// 从字典反序列化分片记录。
  ///
  /// Deserializes a [ChunkRecord] from a dictionary.
  ///
  /// - Parameter map: 原始字典 / Raw dictionary.
  convenience init(from map: [String: Any]) {
    self.init(
      index: map["index"] as? Int ?? 0,
      startByte: (map["startByte"] as? NSNumber)?.int64Value ?? 0,
      endByte: (map["endByte"] as? NSNumber)?.int64Value ?? -1,
      downloadedBytes: max(0, (map["downloadedBytes"] as? NSNumber)?.int64Value ?? 0),
      status: map["status"] as? String ?? "pending",
      retryCount: max(0, map["retryCount"] as? Int ?? 0)
    )
  }

  /// 复制当前分片记录快照。
  ///
  /// Returns a deep copy of this [ChunkRecord].
  ///
  /// - Returns: 新的分片记录副本 / Copied [ChunkRecord].
  func copy() -> ChunkRecord {
    ChunkRecord(
      index: index,
      startByte: startByte,
      endByte: endByte,
      downloadedBytes: downloadedBytes,
      status: status,
      retryCount: retryCount
    )
  }

  /// 序列化为平台通道字典。
  ///
  /// Serializes this chunk to a dictionary.
  ///
  /// - Returns: 字典表示 / Dictionary representation.
  func toMap() -> [String: Any] {
    [
      "index": index,
      "startByte": startByte,
      "endByte": endByte,
      "downloadedBytes": downloadedBytes,
      "status": status,
      "retryCount": retryCount,
    ]
  }
}

/// `.part.meta` Sidecar 分片元数据持久化结构。
///
/// Sidecar `.part.meta` structure storing chunk ranges and checkpoints.
private final class SidecarMetadata {
  let version: Int
  let url: String
  let totalBytes: Int64
  let eTag: String?
  let lastModified: String?
  let chunks: [ChunkRecord]

  /// 创建 Sidecar 元数据实例。
  ///
  /// Creates a [SidecarMetadata] instance.
  init(
    version: Int,
    url: String,
    totalBytes: Int64,
    eTag: String?,
    lastModified: String?,
    chunks: [ChunkRecord]
  ) {
    self.version = version
    self.url = url
    self.totalBytes = totalBytes
    self.eTag = eTag
    self.lastModified = lastModified
    self.chunks = chunks
  }

  /// 从 JSON 字典反序列化 Sidecar 元数据。
  ///
  /// Deserializes [SidecarMetadata] from a JSON dictionary.
  ///
  /// - Parameter map: 原始 JSON 字典 / Raw JSON dictionary.
  convenience init(from map: [String: Any]) {
    let rawChunks = map["chunks"] as? [[String: Any]] ?? []
    self.init(
      version: map["version"] as? Int ?? 1,
      url: map["url"] as? String ?? "",
      totalBytes: (map["totalBytes"] as? NSNumber)?.int64Value ?? -1,
      eTag: map["eTag"] as? String,
      lastModified: map["lastModified"] as? String,
      chunks: rawChunks.map { ChunkRecord(from: $0) }
    )
  }

  /// 校验元数据是否与目标 URL 匹配且区间连续覆盖 `[0, totalBytes - 1]`。
  ///
  /// Validates URL match and contiguous chunk coverage of `[0, totalBytes - 1]`.
  ///
  /// - Parameter expectedUrl: 期望下载 URL / Expected download URL.
  /// - Returns: 合法返回 `true` / `true` if valid.
  func isValid(for expectedUrl: String) -> Bool {
    guard url == expectedUrl && totalBytes > 0 && !chunks.isEmpty else { return false }
    var expectedStart: Int64 = 0
    for c in chunks {
      if c.startByte != expectedStart || c.endByte < c.startByte { return false }
      if c.downloadedBytes < 0 || c.downloadedBytes > c.totalBytes { return false }
      expectedStart = c.endByte + 1
    }
    return expectedStart == totalBytes
  }

  /// 序列化为 JSON 字典。
  ///
  /// Serializes this metadata to a JSON-compatible dictionary.
  ///
  /// - Returns: JSON 字典 / JSON dictionary.
  func toMap() -> [String: Any] {
    var dict: [String: Any] = [
      "version": version,
      "url": url,
      "totalBytes": totalBytes,
      "chunkCount": chunks.count,
      "chunks": chunks.map { $0.toMap() },
    ]
    if let eTag = eTag { dict["eTag"] = eTag }
    if let lastModified = lastModified { dict["lastModified"] = lastModified }
    return dict
  }
}

/// 单任务系统通知配置记录。
///
/// Per-task system notification configuration record.
private struct NotificationConfigRecord {
  let enabled: Bool
  let title: String?
  let runningBody: String?
  let completedBody: String?
  let failedBody: String?
  let showProgress: Bool

  /// 从字典反序列化通知配置。
  ///
  /// Deserializes notification configuration from a dictionary.
  init(from map: [String: Any]?) {
    self.enabled = map?["enabled"] as? Bool ?? true
    self.title = map?["title"] as? String
    self.runningBody = map?["runningBody"] as? String
    self.completedBody = map?["completedBody"] as? String
    self.failedBody = map?["failedBody"] as? String
    self.showProgress = map?["showProgress"] as? Bool ?? true
  }

  /// 序列化为平台通道字典。
  ///
  /// Serializes to a platform channel dictionary.
  func toMap() -> [String: Any?] {
    [
      "enabled": enabled,
      "title": title,
      "runningBody": runningBody,
      "completedBody": completedBody,
      "failedBody": failedBody,
      "showProgress": showProgress,
    ]
  }
}

/// 结构化下载错误记录。
///
/// Structured download error record.
private struct ErrorRecord {
  let code: String
  let message: String
  let httpStatusCode: Int?
  let isRecoverable: Bool

  /// 创建错误记录。
  ///
  /// Creates an [ErrorRecord].
  init(code: String, message: String, httpStatusCode: Int?, isRecoverable: Bool) {
    self.code = code
    self.message = message
    self.httpStatusCode = httpStatusCode
    self.isRecoverable = isRecoverable
  }

  /// 从字典反序列化错误记录。
  ///
  /// Deserializes an [ErrorRecord] from a dictionary.
  init?(from map: [String: Any]?) {
    guard let map = map else { return nil }
    self.code = map["code"] as? String ?? "unknown_error"
    self.message = map["message"] as? String ?? "Unknown error"
    self.httpStatusCode = map["httpStatusCode"] as? Int
    self.isRecoverable = map["isRecoverable"] as? Bool ?? true
  }

  /// 序列化为平台通道字典。
  ///
  /// Serializes to a platform channel dictionary.
  func toMap() -> [String: Any?] {
    [
      "code": code,
      "message": message,
      "httpStatusCode": httpStatusCode,
      "isRecoverable": isRecoverable,
    ]
  }
}

/// 完整下载任务的内存与持久化记录。
///
/// Full in-memory and persisted record of a download task.
private final class TaskRecord {
  let taskId: String
  let url: String
  let saveDirectory: String
  var fileName: String
  var savePath: String
  var status: String
  let group: String
  let priority: String
  let conflictResolution: String
  let method: String
  let postBody: String?
  var downloadedBytes: Int64
  var totalBytes: Int64
  var progress: Double
  var bytesPerSecond: Double
  var estimatedRemainingMs: Int64
  var retryCount: Int
  let maxRetries: Int
  var supportsResume: Bool
  let allowPause: Bool
  let requiresUnmeteredNetwork: Bool
  let expectedChecksum: String?
  let checksumAlgorithm: String
  var computedChecksum: String?
  var mimeType: String?
  var eTag: String?
  var lastModified: String?
  var error: ErrorRecord?
  let createdAtMs: Int64
  var updatedAtMs: Int64
  var completedAtMs: Int64?
  let headers: [String: String]
  let metadata: [String: String]
  let notificationConfig: NotificationConfigRecord
  let multipartConfig: MultipartConfigRecord?
  let maxBytesPerSecond: Int64?
  let retryBaseDelayMs: Int64?
  let expectedFileSize: Int64?
  var isMultipart: Bool
  var chunkCount: Int
  var activeChunkCount: Int
  var chunks: [ChunkRecord]

  /// 创建完整任务记录。
  ///
  /// Creates a [TaskRecord].
  init(
    taskId: String,
    url: String,
    saveDirectory: String,
    fileName: String,
    savePath: String,
    status: String,
    group: String,
    priority: String,
    conflictResolution: String,
    method: String,
    postBody: String?,
    downloadedBytes: Int64,
    totalBytes: Int64,
    progress: Double,
    bytesPerSecond: Double,
    estimatedRemainingMs: Int64,
    retryCount: Int,
    maxRetries: Int,
    supportsResume: Bool,
    allowPause: Bool,
    requiresUnmeteredNetwork: Bool,
    expectedChecksum: String?,
    checksumAlgorithm: String,
    computedChecksum: String?,
    mimeType: String?,
    eTag: String?,
    lastModified: String?,
    error: ErrorRecord?,
    createdAtMs: Int64,
    updatedAtMs: Int64,
    completedAtMs: Int64?,
    headers: [String: String],
    metadata: [String: String],
    notificationConfig: NotificationConfigRecord,
    multipartConfig: MultipartConfigRecord? = nil,
    maxBytesPerSecond: Int64? = nil,
    retryBaseDelayMs: Int64? = nil,
    expectedFileSize: Int64? = nil,
    isMultipart: Bool = false,
    chunkCount: Int = 1,
    activeChunkCount: Int = 0,
    chunks: [ChunkRecord] = []
  ) {
    self.taskId = taskId
    self.url = url
    self.saveDirectory = saveDirectory
    self.fileName = fileName
    self.savePath = savePath
    self.status = status
    self.group = group
    self.priority = priority
    self.conflictResolution = conflictResolution
    self.method = method
    self.postBody = postBody
    self.downloadedBytes = downloadedBytes
    self.totalBytes = totalBytes
    self.progress = progress
    self.bytesPerSecond = bytesPerSecond
    self.estimatedRemainingMs = estimatedRemainingMs
    self.retryCount = retryCount
    self.maxRetries = maxRetries
    self.supportsResume = supportsResume
    self.allowPause = allowPause
    self.requiresUnmeteredNetwork = requiresUnmeteredNetwork
    self.expectedChecksum = expectedChecksum
    self.checksumAlgorithm = checksumAlgorithm
    self.computedChecksum = computedChecksum
    self.mimeType = mimeType
    self.eTag = eTag
    self.lastModified = lastModified
    self.error = error
    self.createdAtMs = createdAtMs
    self.updatedAtMs = updatedAtMs
    self.completedAtMs = completedAtMs
    self.headers = headers
    self.metadata = metadata
    self.notificationConfig = notificationConfig
    self.multipartConfig = multipartConfig
    self.maxBytesPerSecond = maxBytesPerSecond
    self.retryBaseDelayMs = retryBaseDelayMs
    self.expectedFileSize = expectedFileSize
    self.isMultipart = isMultipart
    self.chunkCount = chunkCount
    self.activeChunkCount = activeChunkCount
    self.chunks = chunks
  }

  /// 从持久化字典反序列化任务记录（完全兼容旧版数据）。
  ///
  /// Deserializes a [TaskRecord] from a persisted dictionary with backward compatibility.
  ///
  /// - Parameter map: 原始字典 / Raw dictionary.
  convenience init(from map: [String: Any]) {
    let rawHeaders = map["headers"] as? [String: Any] ?? [:]
    var parsedHeaders: [String: String] = [:]
    for (k, v) in rawHeaders { parsedHeaders[k] = "\(v)" }

    let rawMeta = map["metadata"] as? [String: Any] ?? [:]
    var parsedMeta: [String: String] = [:]
    for (k, v) in rawMeta { parsedMeta[k] = "\(v)" }

    let rawChunks = map["chunks"] as? [[String: Any]] ?? []
    let parsedChunks = rawChunks.map { raw -> ChunkRecord in
      let c = ChunkRecord(from: raw)
      if c.status == "running" { c.status = "paused" }
      return c
    }

    self.init(
      taskId: map["taskId"] as? String ?? UUID().uuidString,
      url: map["url"] as? String ?? "",
      saveDirectory: map["saveDirectory"] as? String ?? "",
      fileName: map["fileName"] as? String ?? "",
      savePath: map["savePath"] as? String ?? "",
      status: map["status"] as? String ?? "paused",
      group: map["group"] as? String ?? "default",
      priority: map["priority"] as? String ?? "normal",
      conflictResolution: map["conflictResolution"] as? String ?? "overwrite",
      method: map["method"] as? String ?? "GET",
      postBody: map["postBody"] as? String,
      downloadedBytes: (map["downloadedBytes"] as? NSNumber)?.int64Value ?? 0,
      totalBytes: (map["totalBytes"] as? NSNumber)?.int64Value ?? -1,
      progress: (map["progress"] as? NSNumber)?.doubleValue ?? 0.0,
      bytesPerSecond: 0.0,
      estimatedRemainingMs: -1,
      retryCount: map["retryCount"] as? Int ?? 0,
      maxRetries: map["maxRetries"] as? Int ?? 2,
      supportsResume: map["supportsResume"] as? Bool ?? true,
      allowPause: map["allowPause"] as? Bool ?? true,
      requiresUnmeteredNetwork: map["requiresUnmeteredNetwork"] as? Bool ?? false,
      expectedChecksum: map["expectedChecksum"] as? String,
      checksumAlgorithm: map["checksumAlgorithm"] as? String ?? "sha256",
      computedChecksum: map["computedChecksum"] as? String,
      mimeType: map["mimeType"] as? String,
      eTag: map["eTag"] as? String,
      lastModified: map["lastModified"] as? String,
      error: ErrorRecord(from: map["error"] as? [String: Any]),
      createdAtMs: (map["createdAtMs"] as? NSNumber)?.int64Value ?? 0,
      updatedAtMs: (map["updatedAtMs"] as? NSNumber)?.int64Value ?? 0,
      completedAtMs: (map["completedAtMs"] as? NSNumber)?.int64Value,
      headers: parsedHeaders,
      metadata: parsedMeta,
      notificationConfig: NotificationConfigRecord(from: map["notificationConfig"] as? [String: Any]),
      multipartConfig: (map["multipartConfig"] as? [String: Any]).map {
        MultipartConfigRecord(from: $0)
      },
      maxBytesPerSecond: (map["maxBytesPerSecond"] as? NSNumber)?.int64Value,
      retryBaseDelayMs: (map["retryBaseDelayMs"] as? NSNumber)?.int64Value,
      expectedFileSize: (map["expectedFileSize"] as? NSNumber)?.int64Value,
      isMultipart: map["isMultipart"] as? Bool ?? false,
      chunkCount: map["chunkCount"] as? Int ?? (parsedChunks.isEmpty ? 1 : parsedChunks.count),
      activeChunkCount: 0,
      chunks: parsedChunks
    )
  }

  /// 序列化为平台通道及持久化字典。
  ///
  /// Serializes this task snapshot to a dictionary.
  ///
  /// - Returns: 字典表示 / Dictionary representation.
  func toMap() -> [String: Any?] {
    [
      "taskId": taskId,
      "url": url,
      "saveDirectory": saveDirectory,
      "fileName": fileName,
      "savePath": savePath,
      "status": status,
      "group": group,
      "priority": priority,
      "conflictResolution": conflictResolution,
      "method": method,
      "postBody": postBody,
      "downloadedBytes": downloadedBytes,
      "totalBytes": totalBytes,
      "progress": progress,
      "bytesPerSecond": bytesPerSecond,
      "estimatedRemainingMs": estimatedRemainingMs,
      "retryCount": retryCount,
      "maxRetries": maxRetries,
      "supportsResume": supportsResume,
      "allowPause": allowPause,
      "requiresUnmeteredNetwork": requiresUnmeteredNetwork,
      "expectedChecksum": expectedChecksum,
      "checksumAlgorithm": checksumAlgorithm,
      "computedChecksum": computedChecksum,
      "mimeType": mimeType,
      "eTag": eTag,
      "lastModified": lastModified,
      "error": error?.toMap(),
      "createdAtMs": createdAtMs,
      "updatedAtMs": updatedAtMs,
      "completedAtMs": completedAtMs,
      "headers": headers,
      "metadata": metadata,
      "notificationConfig": notificationConfig.toMap(),
      "multipartConfig": multipartConfig?.toMap(),
      "maxBytesPerSecond": maxBytesPerSecond,
      "retryBaseDelayMs": retryBaseDelayMs,
      "expectedFileSize": expectedFileSize,
      "isMultipart": isMultipart,
      "chunkCount": chunkCount,
      "activeChunkCount": activeChunkCount,
      "chunks": chunks.map { $0.toMap() },
    ]
  }
}
