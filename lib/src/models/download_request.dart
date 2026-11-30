import 'download_enums.dart';
import 'multipart_download_config.dart';

/// 单任务系统通知展示配置。
///
/// Configuration for per-task system notification display.
class DownloadNotificationConfig {
  /// 创建单任务通知配置实例。
  ///
  /// Creates a notification configuration for a download task.
  ///
  /// - [enabled]：是否为该任务展示系统通知，默认 `true`。/ Whether system notifications should be displayed for this task (defaults to `true`).
  /// - [title]：自定义通知标题，留空时默认使用文件名。/ Custom notification title (defaults to the file name if omitted).
  /// - [runningBody]：下载中通知文案模板，支持 `{progress}`、`{speed}`、`{fileName}` 占位符。/ Custom notification body template while downloading, supporting `{progress}`, `{speed}`, and `{fileName}`.
  /// - [completedBody]：下载完成时的通知文案。/ Custom notification body displayed when the download completes.
  /// - [failedBody]：下载失败时的通知文案。/ Custom notification body displayed when the download fails.
  /// - [showProgress]：是否在系统通知中显示确定进度条，默认 `true`。/ Whether to show a determinate progress bar in the system notification when supported (defaults to `true`).
  const DownloadNotificationConfig({
    this.enabled = true,
    this.title,
    this.runningBody,
    this.completedBody,
    this.failedBody,
    this.showProgress = true,
  });

  /// 是否为该任务展示系统通知。
  ///
  /// Whether system notifications should be displayed for this task.
  final bool enabled;

  /// 自定义通知标题（省略时默认使用文件名）。
  ///
  /// Custom notification title (defaults to the file name if omitted).
  final String? title;

  /// 下载中通知正文模板（支持 `{progress}`、`{speed}` 与 `{fileName}` 占位符）。
  ///
  /// Custom notification body template while downloading.
  /// Supports `{progress}`, `{speed}`, and `{fileName}` placeholders on native platforms.
  final String? runningBody;

  /// 下载完成时显示的自定义通知正文。
  ///
  /// Custom notification body displayed when the download completes.
  final String? completedBody;

  /// 下载失败时显示的自定义通知正文。
  ///
  /// Custom notification body displayed when the download fails.
  final String? failedBody;

  /// 在支持的平台上是否于系统通知中展示进度条。
  ///
  /// Whether to show a determinate progress bar in the system notification when supported.
  final bool showProgress;

  /// 将通知配置序列化为平台通道映射。
  ///
  /// Converts this configuration to a platform channel map.
  ///
  /// 返回 / Returns: 平台通道传输用的键值映射。/ A key-value map for platform channel transport.
  Map<String, Object?> toMap() => <String, Object?>{
    'enabled': enabled,
    'title': title,
    'runningBody': runningBody,
    'completedBody': completedBody,
    'failedBody': failedBody,
    'showProgress': showProgress,
  };

  /// 从平台通道映射恢复 [DownloadNotificationConfig] 实例。
  ///
  /// Restores a [DownloadNotificationConfig] from a platform channel map.
  ///
  /// - [map]：平台通道映射，为空时返回默认配置。/ Platform channel map; returns default config when null.
  /// 返回 / Returns: 解析后的 [DownloadNotificationConfig]。/ The deserialized [DownloadNotificationConfig].
  factory DownloadNotificationConfig.fromMap(Map<Object?, Object?>? map) {
    if (map == null) {
      return const DownloadNotificationConfig();
    }
    return DownloadNotificationConfig(
      enabled: map['enabled'] as bool? ?? true,
      title: map['title'] as String?,
      runningBody: map['runningBody'] as String?,
      completedBody: map['completedBody'] as String?,
      failedBody: map['failedBody'] as String?,
      showProgress: map['showProgress'] as bool? ?? true,
    );
  }
}

/// 描述待提交给原生后台下载器调度的下载请求。
///
/// Describes a new download request to be scheduled by the native downloader.
class DownloadRequest {
  /// 创建新的 [DownloadRequest] 实例。
  ///
  /// Creates a new [DownloadRequest].
  ///
  /// - [url]：远程 HTTP 或 HTTPS 下载地址。/ Remote HTTP or HTTPS URL of the file to download.
  /// - [saveDirectory]：目标保存目录的绝对路径；传空字符串时自动使用平台默认下载目录。/ Absolute directory path where the file is saved; empty string uses the platform default directory.
  /// - [fileName]：可选目标文件名，省略时从响应头或 URL 推断。/ Optional target file name, inferred from headers or URL when omitted.
  /// - [taskId]：可选自定义唯一任务 ID，省略时由原生端自动生成。/ Optional unique task identifier, generated natively when omitted.
  /// - [group]：任务逻辑分组名，默认 `'default'`。/ Logical group name for filtering tasks (defaults to `'default'`).
  /// - [headers]：自定义 HTTP 请求头。/ Custom HTTP request headers.
  /// - [method]：HTTP 请求方法（`GET` 或 `POST`），默认 [DownloadHttpMethod.get]。/ HTTP request method (`GET` or `POST`, defaults to [DownloadHttpMethod.get]).
  /// - [postBody]：当 [method] 为 [DownloadHttpMethod.post] 时的可选 UTF-8 请求体。/ Optional UTF-8 body payload for POST requests.
  /// - [priority]：任务调度优先级，默认 [DownloadPriority.normal]。/ Queue scheduling priority (defaults to [DownloadPriority.normal]).
  /// - [conflictResolution]：目标文件已存在时的冲突策略，默认 [DownloadConflictResolution.overwrite]。/ Conflict resolution policy if destination exists (defaults to [DownloadConflictResolution.overwrite]).
  /// - [requiresUnmeteredNetwork]：是否仅在非计费网络（Wi-Fi/以太网）下下载，默认 `false`。/ Whether download requires an unmetered network (defaults to `false`).
  /// - [allowPause]：是否允许暂停与断点续传，默认 `true`。/ Whether the task supports pausing and resuming (defaults to `true`).
  /// - [expectedChecksum]：可选预期十六进制校验和。/ Optional expected hexadecimal checksum for verification.
  /// - [checksumAlgorithm]：校验算法，默认 [ChecksumAlgorithm.sha256]。/ Checksum algorithm used when [expectedChecksum] is set (defaults to [ChecksumAlgorithm.sha256]).
  /// - [maxRetries]：瞬时网络错误的最大自动重试次数，默认 `2`。/ Maximum automatic retries on transient errors (defaults to `2`).
  /// - [notificationConfig]：单任务系统通知配置。/ Per-task system notification settings.
  /// - [metadata]：随任务持久化保存的自定义键值元数据。/ Arbitrary key-value metadata persisted alongside the task.
  /// - [multipartConfig]：可选单任务分片下载覆写配置，为 `null` 时继承全局配置。/ Optional per-task multipart configuration override; inherits global config when `null`.
  /// - [maxBytesPerSecond]：可选单任务限速（字节/秒），为 `null` 时继承全局限速策略。/ Optional per-task bandwidth limit in bytes per second; inherits global policy when `null`.
  /// - [retryBaseDelayMs]：可选单任务重试基准延迟（毫秒）。/ Optional per-task retry base delay in milliseconds.
  /// - [expectedFileSize]：可选预期文件总字节数，用于提前磁盘空间校验与完整性校验。/ Optional expected total file size in bytes for early disk space and integrity checks.
  const DownloadRequest({
    required this.url,
    required this.saveDirectory,
    this.fileName,
    this.taskId,
    this.group = 'default',
    this.headers = const <String, String>{},
    this.method = DownloadHttpMethod.get,
    this.postBody,
    this.priority = DownloadPriority.normal,
    this.conflictResolution = DownloadConflictResolution.overwrite,
    this.requiresUnmeteredNetwork = false,
    this.allowPause = true,
    this.expectedChecksum,
    this.checksumAlgorithm = ChecksumAlgorithm.sha256,
    this.maxRetries = 2,
    this.notificationConfig = const DownloadNotificationConfig(),
    this.metadata = const <String, String>{},
    this.multipartConfig,
    this.maxBytesPerSecond,
    this.retryBaseDelayMs,
    this.expectedFileSize,
  });

  /// 待下载文件的远程 HTTP 或 HTTPS 地址。
  ///
  /// Remote HTTP or HTTPS URL of the file to download.
  final String url;

  /// 目标保存目录的绝对路径；传空字符串时由原生平台自动解析默认下载目录。
  ///
  /// Absolute directory path where the downloaded file should be stored.
  /// If empty, the native platform resolves the default downloads directory automatically.
  final String saveDirectory;

  /// 可选目标文件名；省略时从 `Content-Disposition` 响应头或 [url] 末段推断。
  ///
  /// Optional target file name, inferred from `Content-Disposition` or the last segment of [url] when omitted.
  final String? fileName;

  /// 可选调用方指定的唯一任务标识符；省略时由原生端自动生成。
  ///
  /// Optional caller-supplied unique task identifier, generated natively when omitted.
  final String? taskId;

  /// 用于组织与筛选相关任务的逻辑分组名。
  ///
  /// Logical group name for organizing and filtering related tasks.
  final String group;

  /// 自定义 HTTP 请求头（如 `Authorization` 或 `User-Agent`）。
  ///
  /// Custom HTTP request headers (for example, `Authorization` or `User-Agent`).
  final Map<String, String> headers;

  /// HTTP 请求方法（`GET` 或 `POST`）。
  ///
  /// HTTP request method (`GET` or `POST`).
  final DownloadHttpMethod method;

  /// 当 [method] 为 [DownloadHttpMethod.post] 时的可选 UTF-8 请求体。
  ///
  /// Optional UTF-8 body payload when [method] is [DownloadHttpMethod.post].
  final String? postBody;

  /// 当前下载任务的队列调度优先级。
  ///
  /// Queue scheduling priority for this download task.
  final DownloadPriority priority;

  /// 目标文件已存在时的冲突解决策略。
  ///
  /// Conflict resolution policy if the destination file already exists.
  final DownloadConflictResolution conflictResolution;

  /// 是否要求仅在非计费网络（Wi-Fi / 以太网）下执行下载。
  ///
  /// Whether the download should only proceed over unmetered (Wi-Fi / Ethernet) networks.
  final bool requiresUnmeteredNetwork;

  /// 是否允许暂停任务并在磁盘保留 `.part` 断点文件。
  ///
  /// Whether the task supports pausing and resuming with partial `.part` files.
  final bool allowPause;

  /// 可选的预期十六进制校验和，用于下载后完整性校验。
  ///
  /// Optional expected hexadecimal checksum for post-download file integrity verification.
  final String? expectedChecksum;

  /// 当 [expectedChecksum] 非空时使用的校验和算法。
  ///
  /// Checksum algorithm used when [expectedChecksum] is non-null.
  final ChecksumAlgorithm checksumAlgorithm;

  /// 遇到瞬时网络错误时的最大自动重试次数。
  ///
  /// Number of automatic retries on transient network errors before failing.
  final int maxRetries;

  /// 当前下载任务的系统通知配置。
  ///
  /// System notification settings for this download task.
  final DownloadNotificationConfig notificationConfig;

  /// 随任务持久化保存的自定义键值元数据。
  ///
  /// Arbitrary key-value metadata persisted alongside the task.
  final Map<String, String> metadata;

  /// 可选单任务分片下载覆写配置；为 `null` 时继承全局配置。
  ///
  /// Optional per-task multipart download configuration override; inherits global config when `null`.
  final MultipartDownloadConfig? multipartConfig;

  /// 可选单任务限速（字节/秒）；为 `null` 时继承全局限速策略。
  ///
  /// Optional per-task bandwidth limit in bytes per second; inherits global policy when `null`.
  final int? maxBytesPerSecond;

  /// 可选单任务重试基准延迟（毫秒）。
  ///
  /// Optional per-task retry base delay in milliseconds.
  final int? retryBaseDelayMs;

  /// 可选预期文件总字节数，用于提前磁盘空间检查与完整性校验。
  ///
  /// Optional expected total file size in bytes for early disk space and integrity checks.
  final int? expectedFileSize;

  /// 创建当前请求的副本并按需覆写指定字段。
  ///
  /// Creates a copy of this request with selectively overridden fields.
  ///
  /// - [url]：可选，远程下载地址。/ Optional override for remote source URL.
  /// - [saveDirectory]：可选，目标保存目录。/ Optional override for destination directory.
  /// - [fileName]：可选，目标文件名。/ Optional override for target file name.
  /// - [taskId]：可选，唯一任务标识符。/ Optional override for task identifier.
  /// - [group]：可选，任务逻辑分组名。/ Optional override for logical group name.
  /// - [headers]：可选，自定义 HTTP 请求头。/ Optional override for custom HTTP headers.
  /// - [method]：可选，HTTP 请求方法。/ Optional override for HTTP method.
  /// - [postBody]：可选，POST 请求体。/ Optional override for POST body payload.
  /// - [priority]：可选，调度优先级。/ Optional override for queue priority.
  /// - [conflictResolution]：可选，文件冲突处理策略。/ Optional override for conflict resolution policy.
  /// - [requiresUnmeteredNetwork]：可选，是否要求非计费网络。/ Optional override for unmetered network requirement.
  /// - [allowPause]：可选，是否允许暂停与续传。/ Optional override for pause/resume support.
  /// - [expectedChecksum]：可选，预期校验和。/ Optional override for expected checksum.
  /// - [checksumAlgorithm]：可选，校验和算法。/ Optional override for checksum algorithm.
  /// - [maxRetries]：可选，最大自动重试次数。/ Optional override for max automatic retries.
  /// - [notificationConfig]：可选，单任务通知配置。/ Optional override for notification config.
  /// - [metadata]：可选，自定义元数据映射。/ Optional override for task metadata.
  /// - [multipartConfig]：可选，单任务分片下载覆写配置。/ Optional override for per-task multipart config.
  /// - [maxBytesPerSecond]：可选，单任务限速（字节/秒）。/ Optional override for per-task bandwidth limit.
  /// - [retryBaseDelayMs]：可选，单任务重试基准延迟（毫秒）。/ Optional override for per-task retry base delay.
  /// - [expectedFileSize]：可选，预期文件总字节数。/ Optional override for expected file size in bytes.
  /// 返回 / Returns: 新的 [DownloadRequest] 实例。/ A new [DownloadRequest] instance.
  DownloadRequest copyWith({
    String? url,
    String? saveDirectory,
    String? fileName,
    String? taskId,
    String? group,
    Map<String, String>? headers,
    DownloadHttpMethod? method,
    String? postBody,
    DownloadPriority? priority,
    DownloadConflictResolution? conflictResolution,
    bool? requiresUnmeteredNetwork,
    bool? allowPause,
    String? expectedChecksum,
    ChecksumAlgorithm? checksumAlgorithm,
    int? maxRetries,
    DownloadNotificationConfig? notificationConfig,
    Map<String, String>? metadata,
    MultipartDownloadConfig? multipartConfig,
    int? maxBytesPerSecond,
    int? retryBaseDelayMs,
    int? expectedFileSize,
  }) {
    return DownloadRequest(
      url: url ?? this.url,
      saveDirectory: saveDirectory ?? this.saveDirectory,
      fileName: fileName ?? this.fileName,
      taskId: taskId ?? this.taskId,
      group: group ?? this.group,
      headers: headers ?? this.headers,
      method: method ?? this.method,
      postBody: postBody ?? this.postBody,
      priority: priority ?? this.priority,
      conflictResolution: conflictResolution ?? this.conflictResolution,
      requiresUnmeteredNetwork:
          requiresUnmeteredNetwork ?? this.requiresUnmeteredNetwork,
      allowPause: allowPause ?? this.allowPause,
      expectedChecksum: expectedChecksum ?? this.expectedChecksum,
      checksumAlgorithm: checksumAlgorithm ?? this.checksumAlgorithm,
      maxRetries: maxRetries ?? this.maxRetries,
      notificationConfig: notificationConfig ?? this.notificationConfig,
      metadata: metadata ?? this.metadata,
      multipartConfig: multipartConfig ?? this.multipartConfig,
      maxBytesPerSecond: maxBytesPerSecond ?? this.maxBytesPerSecond,
      retryBaseDelayMs: retryBaseDelayMs ?? this.retryBaseDelayMs,
      expectedFileSize: expectedFileSize ?? this.expectedFileSize,
    );
  }

  /// 将当前 [DownloadRequest] 序列化为平台通道映射。
  ///
  /// Serializes this [DownloadRequest] into a platform channel map.
  ///
  /// 返回 / Returns: 适用于平台通道传输的键值映射。/ A key-value map suitable for platform channel transport.
  Map<String, Object?> toMap() => <String, Object?>{
    'url': url,
    'saveDirectory': saveDirectory,
    'fileName': fileName,
    'taskId': taskId,
    'group': group,
    'headers': headers,
    'method': method.wireValue,
    'postBody': postBody,
    'priority': priority.wireValue,
    'conflictResolution': conflictResolution.wireValue,
    'requiresUnmeteredNetwork': requiresUnmeteredNetwork,
    'allowPause': allowPause,
    'expectedChecksum': expectedChecksum,
    'checksumAlgorithm': checksumAlgorithm.wireValue,
    'maxRetries': maxRetries,
    'notificationConfig': notificationConfig.toMap(),
    'metadata': metadata,
    'multipartConfig': multipartConfig?.toMap(),
    'maxBytesPerSecond': maxBytesPerSecond,
    'retryBaseDelayMs': retryBaseDelayMs,
    'expectedFileSize': expectedFileSize,
  };
}
