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

/// 下载完成后用于文件完整性校验的哈希算法枚举。
///
/// Supported cryptographic hash algorithms for post-download file integrity verification.
enum ChecksumAlgorithm {
  /// MD5 摘要算法（32 位十六进制字符串）。
  ///
  /// MD5 message-digest algorithm (32-character hex string).
  md5('md5'),

  /// SHA-256 安全哈希算法（64 位十六进制字符串）。
  ///
  /// SHA-256 cryptographic hash algorithm (64-character hex string).
  sha256('sha256');

  /// 创建 [ChecksumAlgorithm] 枚举实例。
  ///
  /// Creates a [ChecksumAlgorithm] enum value.
  ///
  /// - [wireValue]：平台通道传输使用的字符串值。/ Wire string exchanged over the platform channel.
  const ChecksumAlgorithm(this.wireValue);

  /// 平台通道传输使用的字符串值。
  ///
  /// Wire string value exchanged over the platform channel.
  final String wireValue;

  /// 根据线协议字符串解析 [ChecksumAlgorithm]。
  ///
  /// Parses a [ChecksumAlgorithm] from its wire string.
  ///
  /// - [value]：平台通道字符串，大小写不敏感。/ Case-insensitive wire string value.
  /// 返回 / Returns: 匹配的校验算法；未匹配时默认返回 [ChecksumAlgorithm.sha256]。/ Matching algorithm, defaulting to [ChecksumAlgorithm.sha256].
  static ChecksumAlgorithm fromWire(String? value) {
    for (final algo in ChecksumAlgorithm.values) {
      if (algo.wireValue.toLowerCase() == value?.toLowerCase()) {
        return algo;
      }
    }
    return ChecksumAlgorithm.sha256;
  }
}

/// 下载任务使用的 HTTP 请求方法枚举。
///
/// HTTP request method used for a download task.
enum DownloadHttpMethod {
  /// 标准 HTTP GET 请求。
  ///
  /// Standard HTTP GET request.
  get('GET'),

  /// 携带可选请求体的 HTTP POST 请求。
  ///
  /// HTTP POST request with an optional request body.
  post('POST');

  /// 创建 [DownloadHttpMethod] 枚举实例。
  ///
  /// Creates a [DownloadHttpMethod] enum value.
  ///
  /// - [wireValue]：平台通道传输使用的 HTTP 方法名。/ Wire HTTP method string.
  const DownloadHttpMethod(this.wireValue);

  /// 平台通道传输使用的字符串值。
  ///
  /// Wire string value exchanged over the platform channel.
  final String wireValue;

  /// 根据线协议字符串解析 [DownloadHttpMethod]。
  ///
  /// Parses a [DownloadHttpMethod] from its wire string.
  ///
  /// - [value]：HTTP 方法字符串。/ Wire HTTP method string.
  /// 返回 / Returns: 匹配的 HTTP 方法；非 `POST` 时默认返回 [DownloadHttpMethod.get]。/ Matching HTTP method, defaulting to [DownloadHttpMethod.get].
  static DownloadHttpMethod fromWire(String? value) {
    if (value?.toUpperCase() == 'POST') {
      return DownloadHttpMethod.post;
    }
    return DownloadHttpMethod.get;
  }
}

/// 分片下载前的服务端 Range 能力探测策略枚举。
///
/// Strategy used to probe server byte-range support before starting a multipart download.
enum MultipartProbeStrategy {
  /// 发送 `GET` + `Range: bytes=0-0` 探测（默认）。
  ///
  /// 兼容 S3/OSS/COS/R2 预签名 GET URL（避免 `HEAD` 返回 403），真实校验
  /// `206 Partial Content` 与 `Content-Range`；若服务端返回 `200 OK` 且允许降级，
  /// 则直接复用该响应流完成单流下载，避免二次请求。
  ///
  /// Sends a `GET` request with `Range: bytes=0-0` (default).
  /// Compatible with presigned GET URLs (S3/OSS/COS/R2) where `HEAD` may return 403.
  /// If the server ignores `Range` and returns `200 OK`, the response stream is reused
  /// directly for single-stream download without issuing a second request.
  rangeGet('rangeGet'),

  /// 先发 `HEAD` 检查 `Accept-Ranges: bytes` 与 `Content-Length`；遇 `405`/`501`/`403`
  /// 或缺失范围头时自动降级为 [rangeGet] 探测。
  ///
  /// Sends a `HEAD` request first to inspect `Accept-Ranges: bytes` and `Content-Length`,
  /// automatically falling back to [rangeGet] on `405`/`501`/`403` or missing range headers.
  headFirst('headFirst'),

  /// 仅发 `HEAD` 探测；不支持分片时不降级为 [rangeGet]，直接按 `fallbackToSingleStream` 处理。
  ///
  /// Sends only a `HEAD` probe without falling back to [rangeGet]; unsupported servers
  /// follow `fallbackToSingleStream`.
  headOnly('headOnly');

  /// 创建 [MultipartProbeStrategy] 枚举实例。
  ///
  /// Creates a [MultipartProbeStrategy] enum value.
  ///
  /// - [wireValue]：平台通道传输使用的字符串值。/ Wire string exchanged over the platform channel.
  const MultipartProbeStrategy(this.wireValue);

  /// 平台通道传输使用的字符串值。
  ///
  /// Wire string value exchanged over the platform channel.
  final String wireValue;

  /// 根据线协议字符串解析 [MultipartProbeStrategy]。
  ///
  /// Parses a [MultipartProbeStrategy] from its wire string.
  ///
  /// - [value]：平台通道字符串，可为空。/ Wire string value, may be null.
  /// 返回 / Returns: 匹配的探测策略；未匹配时默认返回 [MultipartProbeStrategy.rangeGet]。/ Matching strategy, defaulting to [MultipartProbeStrategy.rangeGet].
  static MultipartProbeStrategy fromWire(String? value) {
    for (final strategy in MultipartProbeStrategy.values) {
      if (strategy.wireValue == value) {
        return strategy;
      }
    }
    return MultipartProbeStrategy.rangeGet;
  }
}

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
