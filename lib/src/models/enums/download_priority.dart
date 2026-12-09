/// 多任务下载队列的调度优先级枚举。
///
/// Scheduling priority for a download task in the multi-task queue.
enum DownloadPriority {
  /// 最低调度优先级。
  ///
  /// Lowest scheduling priority.
  low(0, 'low'),

  /// 默认调度优先级。
  ///
  /// Default scheduling priority.
  normal(1, 'normal'),

  /// 高调度优先级，优先于 [normal] 和 [low] 出队。
  ///
  /// High scheduling priority, dequeued before [normal] and [low].
  high(2, 'high'),

  /// 最高调度优先级，当有空闲工作槽位时最先出队。
  ///
  /// Highest scheduling priority, dequeued first when a worker slot opens.
  critical(3, 'critical');

  /// 创建 [DownloadPriority] 枚举实例。
  ///
  /// Creates a [DownloadPriority] enum value.
  ///
  /// - [level]：用于队列排序的数值优先级。/ Numeric priority level used for queue ordering.
  /// - [wireValue]：平台通道传输使用的字符串值。/ Wire string exchanged over the platform channel.
  const DownloadPriority(this.level, this.wireValue);

  /// 用于队列排序的数值优先级。
  ///
  /// Numeric priority level used for queue ordering.
  final int level;

  /// 平台通道传输使用的字符串值。
  ///
  /// Wire string value exchanged over the platform channel.
  final String wireValue;

  /// 根据线协议字符串或整数级别解析 [DownloadPriority]。
  ///
  /// Parses a [DownloadPriority] from its wire representation or integer level.
  ///
  /// - [value]：平台通道传回的字符串或整数值。/ Wire string or integer level from the platform channel.
  /// 返回 / Returns: 匹配的优先级枚举；未匹配时默认返回 [DownloadPriority.normal]。/ Matching priority enum, defaulting to [DownloadPriority.normal].
  static DownloadPriority fromWire(Object? value) {
    if (value is int) {
      for (final p in DownloadPriority.values) {
        if (p.level == value) return p;
      }
    }
    if (value is String) {
      for (final p in DownloadPriority.values) {
        if (p.wireValue == value) return p;
      }
    }
    return DownloadPriority.normal;
  }
}
