import Foundation

/// 完整下载任务的内存与持久化记录。
///
/// Full in-memory and persisted record of a download task.
final class TaskRecord {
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
  var retryNotBeforeMs: Int64 = 0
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

