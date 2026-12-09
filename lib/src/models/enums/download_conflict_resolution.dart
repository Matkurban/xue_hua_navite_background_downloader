/// 目标路径已存在同名文件时的冲突处理策略枚举。
///
/// Strategy for handling an existing destination file at the target path.
enum DownloadConflictResolution {
  /// 下载完成后覆盖已存在的目标文件。
  ///
  /// Replace the existing destination file when the download completes.
  overwrite('overwrite'),

  /// 追加数字后缀（如 `filename (1).ext`）以避免覆盖。
  ///
  /// Append a numeric suffix such as `filename (1).ext` to avoid overwriting.
  uniqueName('uniqueName'),

  /// 若目标文件已存在，跳过下载并立即标记任务完成。
  ///
  /// Skip downloading and immediately mark the task as completed if the target file exists.
  skip('skip'),

  /// 若目标文件已存在，直接令下载任务失败。
  ///
  /// Fail the download task if the target file already exists.
  fail('fail');

  /// 创建 [DownloadConflictResolution] 枚举实例。
  ///
  /// Creates a [DownloadConflictResolution] enum value.
  ///
  /// - [wireValue]：平台通道传输使用的字符串值。/ Wire string exchanged over the platform channel.
  const DownloadConflictResolution(this.wireValue);

  /// 平台通道传输使用的字符串值。
  ///
  /// Wire string value exchanged over the platform channel.
  final String wireValue;

  /// 根据线协议字符串解析 [DownloadConflictResolution]。
  ///
  /// Parses a [DownloadConflictResolution] from its wire string.
  ///
  /// - [value]：平台通道字符串，可为空。/ Wire string value, may be null.
  /// 返回 / Returns: 匹配的冲突策略；未匹配时默认返回 [DownloadConflictResolution.overwrite]。/ Matching strategy, defaulting to [DownloadConflictResolution.overwrite].
  static DownloadConflictResolution fromWire(String? value) {
    for (final mode in DownloadConflictResolution.values) {
      if (mode.wireValue == value) return mode;
    }
    return DownloadConflictResolution.overwrite;
  }
}
