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
