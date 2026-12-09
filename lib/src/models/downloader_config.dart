import 'package:flutter/foundation.dart';

import 'multipart_download_config.dart';

/// 原生多任务后台下载器的全局配置模型。
///
/// Global configuration for the native multi-task background downloader.
class DownloaderConfig {
  /// 创建 [DownloaderConfig] 实例。
  ///
  /// Creates a [DownloaderConfig] instance.
  ///
  /// - [maxConcurrentTasks]：允许同时运行的最大任务数（`1`–`16`），默认 `3`。/ Maximum number of concurrent download tasks (`1`–`16`, defaults to `3`).
  /// - [connectTimeoutMs]：建立网络连接的超时时间（毫秒），默认 `15000`。/ Connection timeout in milliseconds (defaults to `15000`).
  /// - [readTimeoutMs]：读取或空闲超时时间（毫秒），默认 `30000`。/ Socket read / inactivity timeout in milliseconds (defaults to `30000`).
  /// - [progressUpdateIntervalMs]：单任务进度事件推送的最小时间间隔（毫秒），默认 `250`。/ Minimum interval in milliseconds between progress events per task (defaults to `250`).
  /// - [enableNotifications]：是否启用系统通知总开关，默认 `true`。/ Master switch enabling native system notifications (defaults to `true`).
  /// - [notificationChannelId]：Android 8.0+ 通知渠道 ID。/ Notification channel identifier for Android 8.0+.
  /// - [notificationChannelName]：Android 8.0+ 通知渠道名称。/ Human-readable notification channel name for Android 8.0+.
  /// - [userAgent]：默认 HTTP `User-Agent` 请求头。/ Default HTTP `User-Agent` header.
  /// - [defaultHeaders]：默认合并到所有请求的 HTTP 请求头。/ Default HTTP headers merged into every request.
  /// - [autoResumeOnStartup]：应用重启后是否自动恢复上次中断的运行中任务，默认 `false`。/ Whether interrupted running tasks should automatically resume on startup (defaults to `false`).
  /// - [multipartConfig]：全局分片多线程下载配置，默认启用 3 线程分片。/ Global multipart download configuration (enabled with 3 threads by default).
  /// - [maxTotalConnections]：全局并发 HTTP 连接总上限（原生侧钳位 `1`–`64`），默认 `12`。/ Global maximum concurrent HTTP connections across all tasks and chunks (clamped to `1`–`64`, defaults to `12`).
  /// - [maxBytesPerSecond]：全局带宽限速（字节/秒，`0` 表示不限速）。/ Global bandwidth limit in bytes per second (`0` means unlimited).
  /// - [bufferSizeBytes]：I/O 读写缓冲区大小（原生侧钳位 `8192`–`1048576`），默认 `64 KiB`。/ Read/write I/O buffer size in bytes (clamped to `8192`–`1048576`, defaults to `64 KiB`).
  /// - [checkDiskSpace]：下载前是否检查目标磁盘剩余空间，默认 `true`。/ Whether to check available disk space before downloading (defaults to `true`).
  /// - [maxRedirects]：允许的最大 HTTP 重定向次数（原生侧钳位 `0`–`30`），默认 `10`。/ Maximum number of HTTP redirects to follow (clamped to `0`–`30`, defaults to `10`).
  const DownloaderConfig({
    this.maxConcurrentTasks = 3,
    this.connectTimeoutMs = 15000,
    this.readTimeoutMs = 30000,
    this.progressUpdateIntervalMs = 250,
    this.enableNotifications = true,
    this.notificationChannelId = 'xue_hua_background_downloader',
    this.notificationChannelName = 'Background Downloads',
    this.userAgent = 'XueHuaNativeBackgroundDownloader/1.2.0',
    this.defaultHeaders = const <String, String>{},
    this.autoResumeOnStartup = false,
    this.multipartConfig = const MultipartDownloadConfig(),
    this.maxTotalConnections = 12,
    this.maxBytesPerSecond = 0,
    this.bufferSizeBytes = 64 * 1024,
    this.checkDiskSpace = true,
    this.maxRedirects = 10,
  });

  /// 允许同时运行的最大下载任务数（`1`–`16`）。
  ///
  /// Maximum number of download tasks allowed to run simultaneously (`1`–`16`).
  final int maxConcurrentTasks;

  /// 连接建立超时时间（毫秒）。
  ///
  /// Connection establishment timeout in milliseconds.
  final int connectTimeoutMs;

  /// 套接字读取/空闲超时时间（毫秒）。
  ///
  /// Socket read / inactivity timeout in milliseconds.
  final int readTimeoutMs;

  /// 每个任务推送进度事件的最小时间间隔（毫秒）。
  ///
  /// Minimum interval in milliseconds between progress event emissions per task.
  final int progressUpdateIntervalMs;

  /// 启用或禁用原生系统进度通知的总开关。
  ///
  /// Master switch enabling or disabling native system progress notifications.
  final bool enableNotifications;

  /// Android 8.0+（API 26+）使用的通知渠道 ID。
  ///
  /// Notification channel identifier used on Android 8.0+ (API 26+).
  final String notificationChannelId;

  /// Android 8.0+（API 26+）使用的通知渠道名称。
  ///
  /// Human-readable notification channel name used on Android 8.0+ (API 26+).
  final String notificationChannelName;

  /// 任务未单独覆写时使用的默认 HTTP `User-Agent` 请求头。
  ///
  /// Default HTTP `User-Agent` header when not overridden by a task.
  final String userAgent;

  /// 合并到每个下载请求中的默认 HTTP 请求头。
  ///
  /// Default HTTP headers merged into every download request.
  final Map<String, String> defaultHeaders;

  /// 启动时是否自动恢复磁盘上持久化且上次被中断的 `running` 任务。
  ///
  /// 为 `false`（默认）时，被中断的任务将以 `paused` 状态恢复以便应用决定是否续传。
  ///
  /// Whether interrupted `running` tasks persisted on disk should automatically resume on startup.
  /// When `false` (default), interrupted tasks are restored in the `paused` state.
  final bool autoResumeOnStartup;

  /// 全局分片多线程下载配置（默认开启，3 线程）。
  ///
  /// Global multipart download configuration (enabled with 3 threads by default).
  final MultipartDownloadConfig multipartConfig;

  /// 全局并发 HTTP 连接总上限（原生侧钳位 `1`–`64`，默认 `12`）。
  ///
  /// Global maximum number of concurrent HTTP connections (clamped to `1`–`64`, defaults to `12`).
  final int maxTotalConnections;

  /// 全局带宽限速（字节/秒，`0` 表示不限速）。
  ///
  /// Global bandwidth throttling limit in bytes per second (`0` means unlimited).
  final int maxBytesPerSecond;

  /// 网络读写缓冲区大小（字节，原生侧钳位 `8192`–`1048576`，默认 `64 KiB`）。
  ///
  /// I/O buffer size in bytes (clamped to `8192`–`1048576`, defaults to `64 KiB`).
  final int bufferSizeBytes;

  /// 下载前是否执行目标路径剩余磁盘空间预检（默认 `true`）。
  ///
  /// Whether to pre-check available disk space before starting a download (defaults to `true`).
  final bool checkDiskSpace;

  /// 允许跟随的最大 HTTP 重定向次数（原生侧钳位 `0`–`30`，默认 `10`）。
  ///
  /// Maximum number of HTTP redirects allowed per request (clamped to `0`–`30`, defaults to `10`).
  final int maxRedirects;

  /// 创建当前配置的副本并按需覆写指定字段。
  ///
  /// Returns a copy of this configuration with the specified fields overridden.
  ///
  /// - [maxConcurrentTasks]：可选，最大同时运行任务数。/ Optional override for maximum concurrent tasks.
  /// - [connectTimeoutMs]：可选，连接超时时间（毫秒）。/ Optional override for connection timeout in ms.
  /// - [readTimeoutMs]：可选，读取超时时间（毫秒）。/ Optional override for read/inactivity timeout in ms.
  /// - [progressUpdateIntervalMs]：可选，进度推送最小间隔（毫秒）。/ Optional override for progress update interval in ms.
  /// - [enableNotifications]：可选，是否启用系统通知。/ Optional override for enabling system notifications.
  /// - [notificationChannelId]：可选，Android 通知渠道 ID。/ Optional override for Android notification channel ID.
  /// - [notificationChannelName]：可选，Android 通知渠道名称。/ Optional override for Android notification channel name.
  /// - [userAgent]：可选，默认 `User-Agent` 请求头。/ Optional override for default `User-Agent` header.
  /// - [defaultHeaders]：可选，全局默认请求头映射。/ Optional override for default HTTP headers.
  /// - [autoResumeOnStartup]：可选，启动时是否自动恢复中断任务。/ Optional override for auto-resume on startup.
  /// - [multipartConfig]：可选，全局分片下载配置。/ Optional override for global multipart config.
  /// - [maxTotalConnections]：可选，全局并发 HTTP 连接总上限。/ Optional override for max total connections.
  /// - [maxBytesPerSecond]：可选，全局带宽限速（字节/秒）。/ Optional override for global bandwidth limit.
  /// - [bufferSizeBytes]：可选，I/O 读写缓冲区大小（字节）。/ Optional override for I/O buffer size in bytes.
  /// - [checkDiskSpace]：可选，是否执行磁盘剩余空间预检。/ Optional override for disk space pre-check.
  /// - [maxRedirects]：可选，最大 HTTP 重定向次数。/ Optional override for max HTTP redirects.
  /// 返回 / Returns: 新的 [DownloaderConfig] 实例。/ A new [DownloaderConfig] instance.
  DownloaderConfig copyWith({
    int? maxConcurrentTasks,
    int? connectTimeoutMs,
    int? readTimeoutMs,
    int? progressUpdateIntervalMs,
    bool? enableNotifications,
    String? notificationChannelId,
    String? notificationChannelName,
    String? userAgent,
    Map<String, String>? defaultHeaders,
    bool? autoResumeOnStartup,
    MultipartDownloadConfig? multipartConfig,
    int? maxTotalConnections,
    int? maxBytesPerSecond,
    int? bufferSizeBytes,
    bool? checkDiskSpace,
    int? maxRedirects,
  }) {
    return DownloaderConfig(
      maxConcurrentTasks: maxConcurrentTasks ?? this.maxConcurrentTasks,
      connectTimeoutMs: connectTimeoutMs ?? this.connectTimeoutMs,
      readTimeoutMs: readTimeoutMs ?? this.readTimeoutMs,
      progressUpdateIntervalMs:
          progressUpdateIntervalMs ?? this.progressUpdateIntervalMs,
      enableNotifications: enableNotifications ?? this.enableNotifications,
      notificationChannelId:
          notificationChannelId ?? this.notificationChannelId,
      notificationChannelName:
          notificationChannelName ?? this.notificationChannelName,
      userAgent: userAgent ?? this.userAgent,
      defaultHeaders: defaultHeaders ?? this.defaultHeaders,
      autoResumeOnStartup: autoResumeOnStartup ?? this.autoResumeOnStartup,
      multipartConfig: multipartConfig ?? this.multipartConfig,
      maxTotalConnections: maxTotalConnections ?? this.maxTotalConnections,
      maxBytesPerSecond: maxBytesPerSecond ?? this.maxBytesPerSecond,
      bufferSizeBytes: bufferSizeBytes ?? this.bufferSizeBytes,
      checkDiskSpace: checkDiskSpace ?? this.checkDiskSpace,
      maxRedirects: maxRedirects ?? this.maxRedirects,
    );
  }

  /// 将当前全局配置序列化为平台通道映射。
  ///
  /// Serializes this configuration to a platform channel map.
  ///
  /// 返回 / Returns: 适用于平台通道传输的键值映射。/ A key-value map suitable for platform channel transport.
  Map<String, Object?> toMap() => <String, Object?>{
    'maxConcurrentTasks': maxConcurrentTasks,
    'connectTimeoutMs': connectTimeoutMs,
    'readTimeoutMs': readTimeoutMs,
    'progressUpdateIntervalMs': progressUpdateIntervalMs,
    'enableNotifications': enableNotifications,
    'notificationChannelId': notificationChannelId,
    'notificationChannelName': notificationChannelName,
    'userAgent': userAgent,
    'defaultHeaders': defaultHeaders,
    'autoResumeOnStartup': autoResumeOnStartup,
    'multipartConfig': multipartConfig.toMap(),
    'maxTotalConnections': maxTotalConnections,
    'maxBytesPerSecond': maxBytesPerSecond,
    'bufferSizeBytes': bufferSizeBytes,
    'checkDiskSpace': checkDiskSpace,
    'maxRedirects': maxRedirects,
  };

  /// 从平台通道映射反序列化 [DownloaderConfig]。
  ///
  /// Deserializes a [DownloaderConfig] from a platform channel map.
  ///
  /// - [map]：平台通道映射，为空时返回默认配置。/ Platform channel map; returns default config when null.
  /// 返回 / Returns: 解析后的 [DownloaderConfig] 实例。/ The deserialized [DownloaderConfig].
  factory DownloaderConfig.fromMap(Map<Object?, Object?>? map) {
    if (map == null) {
      return const DownloaderConfig();
    }
    final rawHeaders = map['defaultHeaders'];
    final rawMultipart = map['multipartConfig'];
    return DownloaderConfig(
      maxConcurrentTasks: (map['maxConcurrentTasks'] as num?)?.toInt() ?? 3,
      connectTimeoutMs: (map['connectTimeoutMs'] as num?)?.toInt() ?? 15000,
      readTimeoutMs: (map['readTimeoutMs'] as num?)?.toInt() ?? 30000,
      progressUpdateIntervalMs:
          (map['progressUpdateIntervalMs'] as num?)?.toInt() ?? 250,
      enableNotifications: map['enableNotifications'] as bool? ?? true,
      notificationChannelId:
          map['notificationChannelId'] as String? ??
          'xue_hua_background_downloader',
      notificationChannelName:
          map['notificationChannelName'] as String? ?? 'Background Downloads',
      userAgent:
          map['userAgent'] as String? ??
          'XueHuaNativeBackgroundDownloader/1.2.0',
      defaultHeaders: rawHeaders is Map<Object?, Object?>
          ? rawHeaders.map(
              (k, v) => MapEntry(k.toString(), v?.toString() ?? ''),
            )
          : const <String, String>{},
      autoResumeOnStartup: map['autoResumeOnStartup'] as bool? ?? false,
      multipartConfig: rawMultipart is Map<Object?, Object?>
          ? MultipartDownloadConfig.fromMap(rawMultipart)
          : const MultipartDownloadConfig(),
      maxTotalConnections: (map['maxTotalConnections'] as num?)?.toInt() ?? 12,
      maxBytesPerSecond: (map['maxBytesPerSecond'] as num?)?.toInt() ?? 0,
      bufferSizeBytes: (map['bufferSizeBytes'] as num?)?.toInt() ?? (64 * 1024),
      checkDiskSpace: map['checkDiskSpace'] as bool? ?? true,
      maxRedirects: (map['maxRedirects'] as num?)?.toInt() ?? 10,
    );
  }

  /// 比较两个 [DownloaderConfig] 实例的字段值是否完全相等。
  ///
  /// Compares two [DownloaderConfig] instances for value equality.
  ///
  /// - [other]：待比较的目标对象。/ The object to compare with.
  /// 返回 / Returns: 字段值完全一致时返回 `true`。/ `true` if all fields match.
  @override
  bool operator ==(Object other) {
    if (identical(this, other)) return true;
    return other is DownloaderConfig &&
        other.maxConcurrentTasks == maxConcurrentTasks &&
        other.connectTimeoutMs == connectTimeoutMs &&
        other.readTimeoutMs == readTimeoutMs &&
        other.progressUpdateIntervalMs == progressUpdateIntervalMs &&
        other.enableNotifications == enableNotifications &&
        other.notificationChannelId == notificationChannelId &&
        other.notificationChannelName == notificationChannelName &&
        other.userAgent == userAgent &&
        mapEquals(other.defaultHeaders, defaultHeaders) &&
        other.autoResumeOnStartup == autoResumeOnStartup &&
        other.multipartConfig == multipartConfig &&
        other.maxTotalConnections == maxTotalConnections &&
        other.maxBytesPerSecond == maxBytesPerSecond &&
        other.bufferSizeBytes == bufferSizeBytes &&
        other.checkDiskSpace == checkDiskSpace &&
        other.maxRedirects == maxRedirects;
  }

  /// 计算与 [operator ==] 一致的无序哈希值。
  ///
  /// Computes a hash code consistent with [operator ==] using unordered map hashing.
  @override
  int get hashCode => Object.hash(
    maxConcurrentTasks,
    connectTimeoutMs,
    readTimeoutMs,
    progressUpdateIntervalMs,
    enableNotifications,
    notificationChannelId,
    notificationChannelName,
    userAgent,
    Object.hashAllUnordered(
      defaultHeaders.entries.map((e) => Object.hash(e.key, e.value)),
    ),
    autoResumeOnStartup,
    multipartConfig,
    maxTotalConnections,
    maxBytesPerSecond,
    bufferSizeBytes,
    checkDiskSpace,
    maxRedirects,
  );

  /// 返回便于调试日志输出的字符串表示。
  ///
  /// Returns a debug-friendly string representation of this configuration.
  @override
  String toString() =>
      'DownloaderConfig(maxConcurrentTasks: $maxConcurrentTasks, '
      'connectTimeoutMs: $connectTimeoutMs, readTimeoutMs: $readTimeoutMs, '
      'progressUpdateIntervalMs: $progressUpdateIntervalMs, '
      'enableNotifications: $enableNotifications, userAgent: $userAgent, '
      'autoResumeOnStartup: $autoResumeOnStartup, '
      'multipartConfig: $multipartConfig, '
      'maxTotalConnections: $maxTotalConnections, '
      'maxBytesPerSecond: $maxBytesPerSecond, '
      'bufferSizeBytes: $bufferSizeBytes, checkDiskSpace: $checkDiskSpace, '
      'maxRedirects: $maxRedirects)';
}
