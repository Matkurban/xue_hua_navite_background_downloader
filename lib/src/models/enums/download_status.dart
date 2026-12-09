/// 下载任务的生命周期状态枚举。
///
/// Download lifecycle status for a download task.
enum DownloadStatus {
  /// 任务正在队列中等待可用的并发槽位。
  ///
  /// The task is waiting in the queue for an available concurrency slot.
  queued('queued'),

  /// 任务正在积极下载数据。
  ///
  /// The task is actively downloading data.
  running('running'),

  /// 任务已暂停，已下载的部分数据保留在磁盘上。
  ///
  /// The task has been paused and its partial progress is preserved on disk.
  paused('paused'),

  /// 任务已完成下载（如配置了校验和，则已通过校验）。
  ///
  /// The task has finished downloading (and passed checksum verification if configured).
  completed('completed'),

  /// 任务在下载或校验过程中发生错误。
  ///
  /// The task encountered an error during download or verification.
  failed('failed'),

  /// 任务已被调用方显式取消。
  ///
  /// The task was explicitly canceled by the caller.
  canceled('canceled');

  /// 使用平台通道线协议值创建 [DownloadStatus] 枚举实例。
  ///
  /// Creates a [DownloadStatus] enum value with its platform channel wire value.
  ///
  /// - [wireValue]：平台通道传输使用的字符串值。/ Wire string exchanged over the platform channel.
  const DownloadStatus(this.wireValue);

  /// 平台通道传输使用的字符串值。
  ///
  /// Wire string value exchanged over the platform channel.
  final String wireValue;

  /// 根据平台通道字符串解析 [DownloadStatus]。
  ///
  /// Parses a [DownloadStatus] from its platform channel string representation.
  ///
  /// - [value]：平台通道返回的原始字符串，可为空。/ Raw string value from the platform channel, may be null.
  /// 返回 / Returns: 匹配的状态枚举；未匹配时默认返回 [DownloadStatus.queued]。/ Matching status enum, defaulting to [DownloadStatus.queued].
  static DownloadStatus fromWire(String? value) {
    for (final status in DownloadStatus.values) {
      if (status.wireValue == value) {
        return status;
      }
    }
    return DownloadStatus.queued;
  }

  /// 当前状态是否为终止状态（[completed]、[failed] 或 [canceled]）。
  ///
  /// Whether the task is in a terminal state ([completed], [failed], or [canceled]).
  bool get isTerminal =>
      this == DownloadStatus.completed ||
      this == DownloadStatus.failed ||
      this == DownloadStatus.canceled;

  /// 当前状态是否为活跃状态（[queued] 或 [running]）。
  ///
  /// Whether the task is currently active ([queued] or [running]).
  bool get isActive =>
      this == DownloadStatus.queued || this == DownloadStatus.running;
}
