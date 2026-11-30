import 'download_chunk.dart';
import 'download_enums.dart';
import 'download_request.dart';

/// 下载任务失败时的结构化错误详情。
///
/// Structured error details when a [DownloadTask] fails.
class DownloadError {
  /// 创建 [DownloadError] 实例。
  ///
  /// Creates a [DownloadError].
  ///
  /// - [code]：机器可读错误码（如 `network_error`、`http_error`、`insufficient_storage`、`multipart_not_supported`）。/ Machine-readable error code.
  /// - [message]：人类可读的诊断错误信息。/ Human-readable diagnostic error message.
  /// - [httpStatusCode]：可选的远端服务器 HTTP 状态码。/ Optional HTTP status code returned by the remote server.
  /// - [isRecoverable]：该错误是否通常可通过 `resume` 或 `retry` 恢复，默认 `true`。/ Whether the failure can typically be recovered via `resume` or `retry` (defaults to `true`).
  const DownloadError({
    required this.code,
    required this.message,
    this.httpStatusCode,
    this.isRecoverable = true,
  });

  /// 机器可读错误码（如 `network_error`、`http_error`、`checksum_mismatch`、`file_exists`、`disk_error`、`insufficient_storage`、`multipart_not_supported`、`etag_mismatch`）。
  ///
  /// Machine-readable error code (e.g., `network_error`, `http_error`, `checksum_mismatch`, `file_exists`, `disk_error`, `insufficient_storage`, `multipart_not_supported`, `etag_mismatch`).
  final String code;

  /// 人类可读的诊断错误信息。
  ///
  /// Human-readable diagnostic error message.
  final String message;

  /// 远端服务器返回的可选 HTTP 状态码。
  ///
  /// Optional HTTP status code returned by the remote server.
  final int? httpStatusCode;

  /// 该错误是否通常可通过 `resume` 或 `retry` 恢复。
  ///
  /// Whether the failure can typically be recovered via `resume` or `retry`.
  final bool isRecoverable;

  /// 将错误详情序列化为平台通道映射。
  ///
  /// Serializes this error to a platform channel map.
  ///
  /// 返回 / Returns: 键值映射。/ A key-value map.
  Map<String, Object?> toMap() => <String, Object?>{
    'code': code,
    'message': message,
    'httpStatusCode': httpStatusCode,
    'isRecoverable': isRecoverable,
  };

  /// 从平台通道映射反序列化 [DownloadError]。
  ///
  /// Deserializes a [DownloadError] from a platform channel map.
  ///
  /// - [map]：平台通道传回的错误映射。/ Error map received over the platform channel.
  /// 返回 / Returns: 解析后的 [DownloadError]。/ The parsed [DownloadError].
  factory DownloadError.fromMap(Map<Object?, Object?> map) {
    return DownloadError(
      code: map['code'] as String? ?? 'unknown_error',
      message: map['message'] as String? ?? 'Unknown download error',
      httpStatusCode: (map['httpStatusCode'] as num?)?.toInt(),
      isRecoverable: map['isRecoverable'] as bool? ?? true,
    );
  }

  /// 返回便于调试与日志输出的错误描述字符串。
  ///
  /// Returns a debug-friendly string representation of this error.
  @override
  String toString() =>
      'DownloadError(code: $code, httpStatusCode: $httpStatusCode, message: $message)';
}

/// 由原生后台下载器管理的不可变下载任务快照。
///
/// Immutable snapshot of a download task managed by the native background downloader.
class DownloadTask {
  /// 创建 [DownloadTask] 快照实例。
  ///
  /// Creates a [DownloadTask] snapshot.
  ///
  /// - [taskId]：任务唯一标识符。/ Unique task identifier.
  /// - [url]：远程源地址。/ Remote source URL.
  /// - [saveDirectory]：解析后的保存目录。/ Resolved destination directory.
  /// - [fileName]：解析后的目标文件名。/ Resolved destination file name.
  /// - [savePath]：完整目标文件路径。/ Full destination file path.
  /// - [status]：当前任务生命周期状态。/ Current lifecycle status.
  /// - [group]：任务逻辑分组名，默认 `'default'`。/ Logical group name (defaults to `'default'`).
  /// - [priority]：队列调度优先级，默认 [DownloadPriority.normal]。/ Scheduling priority (defaults to [DownloadPriority.normal]).
  /// - [conflictResolution]：文件冲突解决策略，默认 [DownloadConflictResolution.overwrite]。/ File conflict resolution policy.
  /// - [downloadedBytes]：已写入磁盘的总字节数。/ Total bytes downloaded so far.
  /// - [totalBytes]：预期总字节数，未知时为 `-1`。/ Expected total size in bytes, or `-1` if unknown.
  /// - [progress]：归一化下载进度（`0.0`–`1.0`），未知总大小时可为 `-1.0`。/ Normalized progress (`0.0`–`1.0`) or `-1.0` if indeterminate.
  /// - [bytesPerSecond]：平滑后的当前下载速率（字节/秒）。/ Smoothed download speed in bytes per second.
  /// - [estimatedRemainingMs]：预估剩余耗时（毫秒），未知时为 `-1`。/ Estimated remaining time in milliseconds, or `-1` if unknown.
  /// - [retryCount]：已执行的自动重试次数。/ Number of automatic retries attempted so far.
  /// - [maxRetries]：最大自动重试次数。/ Maximum automatic retries configured.
  /// - [supportsResume]：当前服务端与任务状态是否支持断点续传。/ Whether the task currently supports resuming.
  /// - [requiresUnmeteredNetwork]：是否仅允许非计费网络。/ Whether unmetered network is required.
  /// - [expectedChecksum]：可选预期校验和。/ Expected checksum if verification was requested.
  /// - [checksumAlgorithm]：校验和算法。/ Checksum algorithm used.
  /// - [computedChecksum]：下载完成后原生端计算得到的实际校验和。/ Actual checksum computed upon completion.
  /// - [mimeType]：服务端报告的 MIME 类型。/ Server-reported MIME type.
  /// - [eTag]：服务端报告的 `ETag` 或 `Last-Modified` 验证器。/ Server-reported `ETag` or `Last-Modified` validator.
  /// - [error]：当状态为 [DownloadStatus.failed] 时的错误详情。/ Error details when [status] is [DownloadStatus.failed].
  /// - [createdAtMs]：任务创建时间戳（毫秒）。/ Creation epoch timestamp in milliseconds.
  /// - [updatedAtMs]：任务最近更新时间戳（毫秒）。/ Last update epoch timestamp in milliseconds.
  /// - [completedAtMs]：任务完成时间戳（毫秒）。/ Completion epoch timestamp in milliseconds.
  /// - [headers]：与任务关联的自定义 HTTP 请求头。/ Custom HTTP headers associated with this task.
  /// - [metadata]：随任务持久化的自定义元数据。/ Arbitrary caller metadata persisted with this task.
  /// - [notificationConfig]：任务系统通知配置。/ Per-task system notification configuration.
  /// - [isMultipart]：任务当前是否处于分片多线程下载模式，默认 `false`。/ Whether this task is using multipart downloading (defaults to `false`).
  /// - [chunkCount]：分片总数（单流时为 `1`），默认 `1`。/ Total number of chunks (`1` for single-stream, defaults to `1`).
  /// - [activeChunkCount]：当前正在并发下载的活跃分片数，默认 `0`。/ Number of chunks currently downloading concurrently (defaults to `0`).
  /// - [chunks]：各分片的详细状态快照列表，默认为空列表。/ Detailed snapshots of individual download chunks (defaults to empty).
  const DownloadTask({
    required this.taskId,
    required this.url,
    required this.saveDirectory,
    required this.fileName,
    required this.savePath,
    required this.status,
    this.group = 'default',
    this.priority = DownloadPriority.normal,
    this.conflictResolution = DownloadConflictResolution.overwrite,
    this.downloadedBytes = 0,
    this.totalBytes = -1,
    this.progress = 0.0,
    this.bytesPerSecond = 0.0,
    this.estimatedRemainingMs = -1,
    this.retryCount = 0,
    this.maxRetries = 2,
    this.supportsResume = false,
    this.requiresUnmeteredNetwork = false,
    this.expectedChecksum,
    this.checksumAlgorithm = ChecksumAlgorithm.sha256,
    this.computedChecksum,
    this.mimeType,
    this.eTag,
    this.error,
    this.createdAtMs = 0,
    this.updatedAtMs = 0,
    this.completedAtMs,
    this.headers = const <String, String>{},
    this.metadata = const <String, String>{},
    this.notificationConfig = const DownloadNotificationConfig(),
    this.isMultipart = false,
    this.chunkCount = 1,
    this.activeChunkCount = 0,
    this.chunks = const <DownloadChunk>[],
  });

  /// 任务唯一标识符。
  ///
  /// Unique task identifier.
  final String taskId;

  /// 远程源地址。
  ///
  /// Remote source URL.
  final String url;

  /// 解析后的目标保存目录。
  ///
  /// Resolved directory where the file is being saved.
  final String saveDirectory;

  /// 解析后的目标文件名。
  ///
  /// Resolved destination file name.
  final String fileName;

  /// 完整目标文件路径（`saveDirectory/fileName`）。
  ///
  /// Full destination file path (`saveDirectory/fileName`).
  final String savePath;

  /// 下载任务当前的生命周期状态。
  ///
  /// Current lifecycle status of the download task.
  final DownloadStatus status;

  /// 分配给此任务的逻辑分组名。
  ///
  /// Logical group name assigned to this task.
  final String group;

  /// 队列调度优先级。
  ///
  /// Queue scheduling priority.
  final DownloadPriority priority;

  /// 文件冲突解决策略。
  ///
  /// File conflict resolution strategy.
  final DownloadConflictResolution conflictResolution;

  /// 已写入磁盘的累计字节数。
  ///
  /// Number of bytes written to disk so far.
  final int downloadedBytes;

  /// 预期文件总字节数，未知时为 `-1`。
  ///
  /// Total expected file size in bytes, or `-1` if unknown.
  final int totalBytes;

  /// 归一化下载进度（`0.0` 到 `1.0`），未知总大小时为 `-1.0`。
  ///
  /// Normalized download progress between `0.0` and `1.0`, or `-1.0` if indeterminate.
  final double progress;

  /// 平滑后的当前下载速度（字节/秒）。
  ///
  /// Smoothed current download speed in bytes per second.
  final double bytesPerSecond;

  /// 预估剩余下载时间（毫秒），未知时为 `-1`。
  ///
  /// Estimated remaining time in milliseconds, or `-1` if unknown.
  final int estimatedRemainingMs;

  /// 已尝试的自动重试次数。
  ///
  /// Number of automatic retries attempted so far.
  final int retryCount;

  /// 为该任务配置的最大自动重试次数。
  ///
  /// Maximum automatic retries configured for this task.
  final int maxRetries;

  /// 服务端与当前任务状态是否支持 HTTP `Range` / 断点续传。
  ///
  /// Whether the server and task state currently support HTTP `Range` / resume continuation.
  final bool supportsResume;

  /// 该任务是否要求非计费网络。
  ///
  /// Whether this task requires an unmetered network connection.
  final bool requiresUnmeteredNetwork;

  /// 若请求了完整性校验，则为预期校验和字符串。
  ///
  /// Expected checksum string if integrity verification was requested.
  final String? expectedChecksum;

  /// 完整性校验使用的哈希算法。
  ///
  /// Checksum algorithm used for integrity verification.
  final ChecksumAlgorithm checksumAlgorithm;

  /// 原生下载器在完成时计算得到的实际校验和。
  ///
  /// Actual checksum computed by the native downloader upon completion.
  final String? computedChecksum;

  /// 服务端返回的 MIME 类型（`Content-Type`）。
  ///
  /// Server-reported MIME type (`Content-Type`), if available.
  final String? mimeType;

  /// 服务端返回的 `ETag` 或 `Last-Modified` 续传校验标识。
  ///
  /// Server-reported `ETag` or `Last-Modified` validator for safe resumption.
  final String? eTag;

  /// 当 [status] 为 [DownloadStatus.failed] 时的错误详情。
  ///
  /// Error details if [status] is [DownloadStatus.failed].
  final DownloadError? error;

  /// 任务创建时的毫秒级时间戳。
  ///
  /// Epoch timestamp in milliseconds when the task was created.
  final int createdAtMs;

  /// 任务最后更新时的毫秒级时间戳。
  ///
  /// Epoch timestamp in milliseconds when the task was last updated.
  final int updatedAtMs;

  /// 任务完成时的毫秒级时间戳（如已完成）。
  ///
  /// Epoch timestamp in milliseconds when the task completed, if applicable.
  final int? completedAtMs;

  /// 与任务关联的自定义 HTTP 请求头。
  ///
  /// Custom HTTP headers associated with this task.
  final Map<String, String> headers;

  /// 随任务持久化的自定义元数据。
  ///
  /// Arbitrary caller metadata persisted with this task.
  final Map<String, String> metadata;

  /// 该任务的系统通知配置。
  ///
  /// System notification configuration for this task.
  final DownloadNotificationConfig notificationConfig;

  /// 当前任务是否采用分片多线程下载模式。
  ///
  /// Whether this task is using multipart concurrent downloading.
  final bool isMultipart;

  /// 当前任务的分片总数（单流下载时为 `1`）。
  ///
  /// Total number of chunks for this task (`1` for single-stream).
  final int chunkCount;

  /// 当前正在并发执行的活跃分片数。
  ///
  /// Number of chunks actively downloading in parallel.
  final int activeChunkCount;

  /// 各分片的状态与进度快照列表。
  ///
  /// Snapshot list of individual download chunks.
  final List<DownloadChunk> chunks;

  /// 预估剩余下载时长，未知或未运行时返回 `null`。
  ///
  /// Estimated remaining duration, or `null` if unknown or not running.
  Duration? get estimatedRemaining => estimatedRemainingMs > 0
      ? Duration(milliseconds: estimatedRemainingMs)
      : null;

  /// 以 [DateTime] 形式表示的任务创建时间。
  ///
  /// Created timestamp as a [DateTime].
  DateTime get createdAt => DateTime.fromMillisecondsSinceEpoch(createdAtMs);

  /// 以 [DateTime] 形式表示的任务最近更新时间。
  ///
  /// Last updated timestamp as a [DateTime].
  DateTime get updatedAt => DateTime.fromMillisecondsSinceEpoch(updatedAtMs);

  /// 以 [DateTime] 形式表示的任务完成时间（未完成时为 `null`）。
  ///
  /// Completed timestamp as a [DateTime], if completed.
  DateTime? get completedAt => completedAtMs != null && completedAtMs! > 0
      ? DateTime.fromMillisecondsSinceEpoch(completedAtMs!)
      : null;

  /// 从平台通道映射反序列化 [DownloadTask]，完全兼容缺失 v1.1.0 分片字段的旧数据。
  ///
  /// Deserializes a [DownloadTask] from a platform channel map, remaining backward compatible
  /// with older payloads lacking v1.1.0 multipart fields.
  ///
  /// - [map]：平台通道传回的任务映射。/ Task map received over the platform channel.
  /// 返回 / Returns: 解析后的 [DownloadTask]。/ The parsed [DownloadTask].
  factory DownloadTask.fromMap(Map<Object?, Object?> map) {
    final rawError = map['error'];
    final rawHeaders = map['headers'];
    final rawMetadata = map['metadata'];
    final rawNotification = map['notificationConfig'];
    final rawChunks = map['chunks'];

    final downloaded = (map['downloadedBytes'] as num?)?.toInt() ?? 0;
    final total = (map['totalBytes'] as num?)?.toInt() ?? -1;
    double rawProgress = (map['progress'] as num?)?.toDouble() ?? 0.0;
    if (rawProgress == 0.0 && total > 0 && downloaded > 0) {
      rawProgress = (downloaded / total).clamp(0.0, 1.0);
    }

    final parsedChunks = rawChunks is List<Object?>
        ? rawChunks
              .whereType<Map<Object?, Object?>>()
              .map(DownloadChunk.fromMap)
              .toList(growable: false)
        : const <DownloadChunk>[];

    final parsedChunkCount =
        (map['chunkCount'] as num?)?.toInt() ??
        (parsedChunks.isNotEmpty ? parsedChunks.length : 1);

    return DownloadTask(
      taskId: map['taskId'] as String? ?? '',
      url: map['url'] as String? ?? '',
      saveDirectory: map['saveDirectory'] as String? ?? '',
      fileName: map['fileName'] as String? ?? '',
      savePath: map['savePath'] as String? ?? '',
      status: DownloadStatus.fromWire(map['status'] as String?),
      group: map['group'] as String? ?? 'default',
      priority: DownloadPriority.fromWire(map['priority']),
      conflictResolution: DownloadConflictResolution.fromWire(
        map['conflictResolution'] as String?,
      ),
      downloadedBytes: downloaded,
      totalBytes: total,
      progress: rawProgress,
      bytesPerSecond: (map['bytesPerSecond'] as num?)?.toDouble() ?? 0.0,
      estimatedRemainingMs:
          (map['estimatedRemainingMs'] as num?)?.toInt() ?? -1,
      retryCount: (map['retryCount'] as num?)?.toInt() ?? 0,
      maxRetries: (map['maxRetries'] as num?)?.toInt() ?? 2,
      supportsResume: map['supportsResume'] as bool? ?? false,
      requiresUnmeteredNetwork:
          map['requiresUnmeteredNetwork'] as bool? ?? false,
      expectedChecksum: map['expectedChecksum'] as String?,
      checksumAlgorithm: ChecksumAlgorithm.fromWire(
        map['checksumAlgorithm'] as String?,
      ),
      computedChecksum: map['computedChecksum'] as String?,
      mimeType: map['mimeType'] as String?,
      eTag: map['eTag'] as String?,
      error: rawError is Map<Object?, Object?>
          ? DownloadError.fromMap(rawError)
          : null,
      createdAtMs: (map['createdAtMs'] as num?)?.toInt() ?? 0,
      updatedAtMs: (map['updatedAtMs'] as num?)?.toInt() ?? 0,
      completedAtMs: (map['completedAtMs'] as num?)?.toInt(),
      headers: rawHeaders is Map<Object?, Object?>
          ? rawHeaders.map(
              (k, v) => MapEntry(k.toString(), v?.toString() ?? ''),
            )
          : const <String, String>{},
      metadata: rawMetadata is Map<Object?, Object?>
          ? rawMetadata.map(
              (k, v) => MapEntry(k.toString(), v?.toString() ?? ''),
            )
          : const <String, String>{},
      notificationConfig: rawNotification is Map<Object?, Object?>
          ? DownloadNotificationConfig.fromMap(rawNotification)
          : const DownloadNotificationConfig(),
      isMultipart: map['isMultipart'] as bool? ?? false,
      chunkCount: parsedChunkCount,
      activeChunkCount: (map['activeChunkCount'] as num?)?.toInt() ?? 0,
      chunks: parsedChunks,
    );
  }

  /// 将当前 [DownloadTask] 序列化为平台通道映射。
  ///
  /// Serializes this [DownloadTask] to a platform channel map.
  ///
  /// 返回 / Returns: 键值映射。/ A key-value map.
  Map<String, Object?> toMap() => <String, Object?>{
    'taskId': taskId,
    'url': url,
    'saveDirectory': saveDirectory,
    'fileName': fileName,
    'savePath': savePath,
    'status': status.wireValue,
    'group': group,
    'priority': priority.wireValue,
    'conflictResolution': conflictResolution.wireValue,
    'downloadedBytes': downloadedBytes,
    'totalBytes': totalBytes,
    'progress': progress,
    'bytesPerSecond': bytesPerSecond,
    'estimatedRemainingMs': estimatedRemainingMs,
    'retryCount': retryCount,
    'maxRetries': maxRetries,
    'supportsResume': supportsResume,
    'requiresUnmeteredNetwork': requiresUnmeteredNetwork,
    'expectedChecksum': expectedChecksum,
    'checksumAlgorithm': checksumAlgorithm.wireValue,
    'computedChecksum': computedChecksum,
    'mimeType': mimeType,
    'eTag': eTag,
    'error': error?.toMap(),
    'createdAtMs': createdAtMs,
    'updatedAtMs': updatedAtMs,
    'completedAtMs': completedAtMs,
    'headers': headers,
    'metadata': metadata,
    'notificationConfig': notificationConfig.toMap(),
    'isMultipart': isMultipart,
    'chunkCount': chunkCount,
    'activeChunkCount': activeChunkCount,
    'chunks': chunks.map((chunk) => chunk.toMap()).toList(growable: false),
  };
}
