/// 单个下载分片的生命周期状态枚举。
///
/// Lifecycle status of an individual download chunk.
enum DownloadChunkStatus {
  /// 分片尚未开始下载，等待工作线程领取。
  ///
  /// The chunk has not started yet and is waiting for a worker thread.
  pending('pending'),

  /// 分片正在下载中。
  ///
  /// The chunk is actively downloading.
  running('running'),

  /// 分片已暂停，当前进度已持久化保存。
  ///
  /// The chunk has been paused with its progress persisted.
  paused('paused'),

  /// 分片已完整下载并写入磁盘。
  ///
  /// The chunk has finished downloading and been written to disk.
  completed('completed'),

  /// 分片下载失败（已耗尽重试次数或遇到不可恢复错误）。
  ///
  /// The chunk failed after exhausting retries or encountering an unrecoverable error.
  failed('failed');

  /// 创建 [DownloadChunkStatus] 枚举实例。
  ///
  /// Creates a [DownloadChunkStatus] enum value.
  ///
  /// - [wireValue]：平台通道传输使用的字符串值。/ Wire string exchanged over the platform channel.
  const DownloadChunkStatus(this.wireValue);

  /// 平台通道传输使用的字符串值。
  ///
  /// Wire string value exchanged over the platform channel.
  final String wireValue;

  /// 根据线协议字符串解析 [DownloadChunkStatus]。
  ///
  /// Parses a [DownloadChunkStatus] from its wire string.
  ///
  /// - [value]：平台通道字符串，可为空。/ Wire string value, may be null.
  /// 返回 / Returns: 匹配的分片状态；未匹配时默认返回 [DownloadChunkStatus.pending]。/ Matching chunk status, defaulting to [DownloadChunkStatus.pending].
  static DownloadChunkStatus fromWire(String? value) {
    for (final status in DownloadChunkStatus.values) {
      if (status.wireValue == value) {
        return status;
      }
    }
    return DownloadChunkStatus.pending;
  }

  /// 当前分片是否已完成下载。
  ///
  /// Whether this chunk status is [DownloadChunkStatus.completed].
  bool get isCompleted => this == DownloadChunkStatus.completed;
}
