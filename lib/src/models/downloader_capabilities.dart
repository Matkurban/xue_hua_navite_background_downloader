/// 描述当前宿主平台原生下载引擎的能力快照。
///
/// Describes the native capabilities of the active host platform's downloader engine.
class DownloaderCapabilities {
  /// 创建 [DownloaderCapabilities] 实例。
  ///
  /// Creates a [DownloaderCapabilities] snapshot.
  ///
  /// - [platform]：宿主平台标识（`android`、`ios`、`macos`、`windows`、`linux`）。/ Host platform identifier.
  /// - [nativeEngine]：底层原生 HTTP/下载引擎描述。/ Underlying native HTTP/download engine description.
  /// - [supportsBackgroundExecution]：是否支持后台持续下载。/ Whether background execution is supported.
  /// - [supportsPauseResume]：是否支持暂停与断点续传。/ Whether pause and resume are supported.
  /// - [supportsSystemNotifications]：是否支持系统原生通知。/ Whether native system notifications are supported.
  /// - [supportsPersistence]：是否支持跨重启持久化队列。/ Whether task persistence across restarts is supported.
  /// - [supportsChecksumVerification]：是否支持原生 MD5/SHA-256 校验。/ Whether native MD5/SHA-256 verification is supported.
  /// - [supportsNetworkConstraints]：是否支持非计费网络约束检测。/ Whether unmetered network constraints are supported.
  /// - [defaultDownloadDirectory]：默认保存目录路径。/ Default directory path used when `saveDirectory` is empty.
  /// - [taskStorePath]：磁盘任务存储文件绝对路径，默认空字符串。/ Absolute path of the on-disk task store (defaults to empty string).
  /// - [supportsMultipartDownload]：是否支持原生多线程分片下载，默认 `false`（五端 v1.1.0 均返回 `true`）。/ Whether native parallel multipart download is supported (defaults to `false`; `true` on all 5 platforms in v1.1.0).
  /// - [maxThreadsPerTask]：原生引擎支持的单任务最大分片线程数，默认 `16`。/ Maximum concurrent chunk threads per task supported natively (defaults to `16`).
  /// - [supportsBandwidthThrottling]：是否支持全局/单任务带宽限速，默认 `false`（五端 v1.1.0 均返回 `true`）。/ Whether bandwidth throttling is supported (defaults to `false`; `true` on all 5 platforms in v1.1.0).
  const DownloaderCapabilities({
    required this.platform,
    required this.nativeEngine,
    required this.supportsBackgroundExecution,
    required this.supportsPauseResume,
    required this.supportsSystemNotifications,
    required this.supportsPersistence,
    required this.supportsChecksumVerification,
    required this.supportsNetworkConstraints,
    required this.defaultDownloadDirectory,
    this.taskStorePath = '',
    this.supportsMultipartDownload = false,
    this.maxThreadsPerTask = 16,
    this.supportsBandwidthThrottling = false,
  });

  /// 平台标识符（`android`、`ios`、`macos`、`windows` 或 `linux`）。
  ///
  /// Platform identifier (`android`, `ios`, `macos`, `windows`, or `linux`).
  final String platform;

  /// 底层原生 HTTP/下载引擎描述（如 `URLSession`、`HttpURLConnection + ForegroundService`、`WinHTTP`、`libcurl + GLib`）。
  ///
  /// Description of the underlying native HTTP/download engine.
  final String nativeEngine;

  /// 平台是否支持应用最小化或挂起后继续在后台执行下载。
  ///
  /// Whether the platform supports continuing downloads in the background when the app is minimized or suspended.
  final bool supportsBackgroundExecution;

  /// 平台是否支持通过 HTTP `Range` 或原生续传数据暂停并恢复下载。
  ///
  /// Whether the platform supports pausing and resuming downloads via HTTP `Range` or native resume data.
  final bool supportsPauseResume;

  /// 平台是否支持显示下载进度与完成状态的系统通知。
  ///
  /// Whether the platform supports displaying native system notifications for download progress and completion.
  final bool supportsSystemNotifications;

  /// 任务是否会持久化到本地存储以支持跨应用重启恢复。
  ///
  /// Whether tasks are persisted to local storage across application restarts.
  final bool supportsPersistence;

  /// 是否支持原生 MD5 与 SHA-256 校验和验证。
  ///
  /// Whether native MD5 and SHA-256 checksum verification is supported.
  final bool supportsChecksumVerification;

  /// 是否支持非计费网络（Wi-Fi / 以太网）约束检查。
  ///
  /// Whether unmetered network (Wi-Fi / Ethernet) checks are supported.
  final bool supportsNetworkConstraints;

  /// 当 `saveDirectory` 为空时由原生平台使用的默认下载目录。
  ///
  /// Default directory path used by the native platform when `saveDirectory` is empty.
  final String defaultDownloadDirectory;

  /// 磁盘任务存储文件的绝对路径；未上报时为空字符串。
  ///
  /// Absolute path of the on-disk task store; empty when omitted by the native engine.
  final String taskStorePath;

  /// 平台是否支持原生分片多线程并发下载。
  ///
  /// Whether the platform supports native parallel multipart downloading.
  final bool supportsMultipartDownload;

  /// 原生引擎允许的单任务最大分片并发线程数。
  ///
  /// Maximum number of concurrent chunk threads per task supported by the native engine.
  final int maxThreadsPerTask;

  /// 平台是否支持全局与单任务带宽限速。
  ///
  /// Whether the platform supports global and per-task bandwidth throttling.
  final bool supportsBandwidthThrottling;

  /// 从平台通道映射反序列化 [DownloaderCapabilities]。
  ///
  /// Deserializes [DownloaderCapabilities] from a platform channel map.
  ///
  /// - [map]：平台通道传回的能力映射。/ Capability map received over the platform channel.
  /// 返回 / Returns: 解析后的 [DownloaderCapabilities]。/ The parsed [DownloaderCapabilities].
  factory DownloaderCapabilities.fromMap(Map<Object?, Object?> map) {
    return DownloaderCapabilities(
      platform: map['platform'] as String? ?? 'unknown',
      nativeEngine: map['nativeEngine'] as String? ?? 'unknown',
      supportsBackgroundExecution:
          map['supportsBackgroundExecution'] as bool? ?? true,
      supportsPauseResume: map['supportsPauseResume'] as bool? ?? true,
      supportsSystemNotifications:
          map['supportsSystemNotifications'] as bool? ?? true,
      supportsPersistence: map['supportsPersistence'] as bool? ?? true,
      supportsChecksumVerification:
          map['supportsChecksumVerification'] as bool? ?? true,
      supportsNetworkConstraints:
          map['supportsNetworkConstraints'] as bool? ?? true,
      defaultDownloadDirectory:
          map['defaultDownloadDirectory'] as String? ?? '',
      taskStorePath: map['taskStorePath'] as String? ?? '',
      supportsMultipartDownload:
          map['supportsMultipartDownload'] as bool? ?? false,
      maxThreadsPerTask: (map['maxThreadsPerTask'] as num?)?.toInt() ?? 16,
      supportsBandwidthThrottling:
          map['supportsBandwidthThrottling'] as bool? ?? false,
    );
  }

  /// 将当前 [DownloaderCapabilities] 序列化为平台通道映射。
  ///
  /// Serializes [DownloaderCapabilities] to a map.
  ///
  /// 返回 / Returns: 键值映射。/ A key-value map.
  Map<String, Object?> toMap() => <String, Object?>{
    'platform': platform,
    'nativeEngine': nativeEngine,
    'supportsBackgroundExecution': supportsBackgroundExecution,
    'supportsPauseResume': supportsPauseResume,
    'supportsSystemNotifications': supportsSystemNotifications,
    'supportsPersistence': supportsPersistence,
    'supportsChecksumVerification': supportsChecksumVerification,
    'supportsNetworkConstraints': supportsNetworkConstraints,
    'defaultDownloadDirectory': defaultDownloadDirectory,
    'taskStorePath': taskStorePath,
    'supportsMultipartDownload': supportsMultipartDownload,
    'maxThreadsPerTask': maxThreadsPerTask,
    'supportsBandwidthThrottling': supportsBandwidthThrottling,
  };
}
