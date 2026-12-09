import 'enums/multipart_probe_strategy.dart';

/// 分片多线程下载配置，用于控制五端原生分片并发下载行为。
///
/// Configuration for native parallel multipart (chunked) downloading across all platforms.
class MultipartDownloadConfig {
  /// 创建 [MultipartDownloadConfig] 实例。
  ///
  /// Creates a [MultipartDownloadConfig] instance.
  ///
  /// - [enabled]：是否启用分片下载，默认 `true`。/ Whether multipart download is enabled (defaults to `true`).
  /// - [threadsPerTask]：单任务分片并发线程数（原生侧钳位 `1`–`16`），默认 `3`。/ Concurrent chunk threads per task (clamped to `1`–`16` natively, defaults to `3`).
  /// - [minFileSizeBytes]：触发分片下载的最小文件字节阈值，默认 `2 MiB`。/ Minimum file size in bytes required to activate multipart downloading (defaults to `2 MiB`).
  /// - [minChunkSizeBytes]：单个分片的最小字节数，默认 `512 KiB`。/ Minimum size of each chunk in bytes (defaults to `512 KiB`).
  /// - [maxChunkSizeBytes]：单个分片的最大字节数；`0` 表示按 [threadsPerTask] 自适应均分，`> 0` 启用分片池与工作窃取队列（单任务最多 `1024` 分片）。/ Maximum size of each chunk in bytes; `0` splits evenly across [threadsPerTask], while `> 0` enables a work-stealing chunk pool (capped at `1024` chunks per task).
  /// - [probeStrategy]：探测服务端 Range 能力的策略，默认 [MultipartProbeStrategy.rangeGet]。/ Strategy for probing server byte-range support (defaults to [MultipartProbeStrategy.rangeGet]).
  /// - [chunkMaxRetries]：单个分片失败时的最大重试次数，默认 `3`。/ Maximum retry attempts per chunk on transient errors (defaults to `3`).
  /// - [retryBaseDelayMs]：分片指数退避重试的基准延迟（毫秒），默认 `500`。/ Base delay in milliseconds for chunk exponential backoff retries (defaults to `500`).
  /// - [retryMaxDelayMs]：分片指数退避重试的最大延迟上限（毫秒），默认 `5000`。/ Maximum delay cap in milliseconds for chunk retry backoff (defaults to `5000`).
  /// - [fallbackToSingleStream]：服务端不支持分片或无法获取总大小时是否自动降级为单流下载，默认 `true`。/ Whether to fall back to single-stream download when the server does not support ranges (defaults to `true`).
  /// - [validateRangeConsistency]：是否在分片请求中携带 `If-Range` 并校验 `ETag`/`Last-Modified` 一致性，默认 `true`。/ Whether to send `If-Range` and validate `ETag`/`Last-Modified` consistency across chunks (defaults to `true`).
  /// - [preallocateFile]：是否在下载开始前预分配目标 `.part` 文件大小，默认 `true`。/ Whether to preallocate the `.part` file to the total size before writing chunks (defaults to `true`).
  const MultipartDownloadConfig({
    this.enabled = true,
    this.threadsPerTask = 3,
    this.minFileSizeBytes = 2 * 1024 * 1024,
    this.minChunkSizeBytes = 512 * 1024,
    this.maxChunkSizeBytes = 0,
    this.probeStrategy = MultipartProbeStrategy.rangeGet,
    this.chunkMaxRetries = 3,
    this.retryBaseDelayMs = 500,
    this.retryMaxDelayMs = 5000,
    this.fallbackToSingleStream = true,
    this.validateRangeConsistency = true,
    this.preallocateFile = true,
  });

  /// 是否启用分片下载（默认 `true`）。
  ///
  /// Whether multipart downloading is enabled (defaults to `true`).
  final bool enabled;

  /// 单任务分片并发线程数（原生侧钳位 `1`–`16`，默认 `3`）。
  ///
  /// Concurrent chunk worker threads per task (clamped to `1`–`16` natively, defaults to `3`).
  final int threadsPerTask;

  /// 触发分片下载的最小文件字节阈值（默认 `2 MiB`）。
  ///
  /// Minimum file size in bytes required to use multipart downloading (defaults to `2 MiB`).
  final int minFileSizeBytes;

  /// 单个分片的最小字节数（默认 `512 KiB`）。
  ///
  /// Minimum size of a single chunk in bytes (defaults to `512 KiB`).
  final int minChunkSizeBytes;

  /// 单个分片的最大字节数（`0` 表示自适应均分，`> 0` 表示启用分片池工作窃取队列）。
  ///
  /// Maximum size of a single chunk in bytes (`0` for even splitting, `> 0` for work-stealing chunk pool).
  final int maxChunkSizeBytes;

  /// 服务端 Range 支持探测策略。
  ///
  /// Probe strategy used to detect server byte-range support.
  final MultipartProbeStrategy probeStrategy;

  /// 单个分片的最大独立重试次数（默认 `3`）。
  ///
  /// Maximum number of retries for an individual chunk (defaults to `3`).
  final int chunkMaxRetries;

  /// 分片指数退避重试基准延迟（毫秒，默认 `500`）。
  ///
  /// Base delay in milliseconds for chunk retry exponential backoff (defaults to `500`).
  final int retryBaseDelayMs;

  /// 分片指数退避重试最大延迟上限（毫秒，默认 `5000`）。
  ///
  /// Maximum backoff delay in milliseconds for chunk retries (defaults to `5000`).
  final int retryMaxDelayMs;

  /// 当服务端不支持 Range 时是否自动降级为单流下载（默认 `true`）。
  ///
  /// Whether to automatically fall back to single-stream download when range requests are unsupported (defaults to `true`).
  final bool fallbackToSingleStream;

  /// 是否在分片请求中校验 `If-Range` / `ETag` / `Last-Modified` 一致性（默认 `true`）。
  ///
  /// Whether to validate `If-Range` / `ETag` / `Last-Modified` consistency across chunks (defaults to `true`).
  final bool validateRangeConsistency;

  /// 是否预先将 `.part` 文件预分配至总大小以减少碎片并提前发现空间问题（默认 `true`）。
  ///
  /// Whether to preallocate the `.part` file to full size before writing (defaults to `true`).
  final bool preallocateFile;

  /// 创建当前配置的副本并按需覆写指定字段。
  ///
  /// Returns a copy of this configuration with the specified fields overridden.
  ///
  /// - [enabled]：可选，是否启用分片下载。/ Optional override for enabling multipart download.
  /// - [threadsPerTask]：可选，单任务分片并发线程数。/ Optional override for concurrent chunk threads per task.
  /// - [minFileSizeBytes]：可选，触发分片下载的最小文件字节阈值。/ Optional override for minimum file size threshold.
  /// - [minChunkSizeBytes]：可选，单个分片的最小字节数。/ Optional override for minimum chunk size.
  /// - [maxChunkSizeBytes]：可选，单个分片的最大字节数。/ Optional override for maximum chunk size.
  /// - [probeStrategy]：可选，服务端 Range 能力探测策略。/ Optional override for server range probe strategy.
  /// - [chunkMaxRetries]：可选，单个分片最大重试次数。/ Optional override for max retries per chunk.
  /// - [retryBaseDelayMs]：可选，分片重试基准延迟（毫秒）。/ Optional override for retry base delay in ms.
  /// - [retryMaxDelayMs]：可选，分片重试最大延迟上限（毫秒）。/ Optional override for retry max delay in ms.
  /// - [fallbackToSingleStream]：可选，不支持 Range 时是否自动降级单流。/ Optional override for single-stream fallback.
  /// - [validateRangeConsistency]：可选，是否校验 `If-Range`/`ETag`/`Last-Modified` 一致性。/ Optional override for range consistency validation.
  /// - [preallocateFile]：可选，是否预分配 `.part` 文件。/ Optional override for `.part` file preallocation.
  /// 返回 / Returns: 新的 [MultipartDownloadConfig] 实例。/ A new [MultipartDownloadConfig] instance.
  MultipartDownloadConfig copyWith({
    bool? enabled,
    int? threadsPerTask,
    int? minFileSizeBytes,
    int? minChunkSizeBytes,
    int? maxChunkSizeBytes,
    MultipartProbeStrategy? probeStrategy,
    int? chunkMaxRetries,
    int? retryBaseDelayMs,
    int? retryMaxDelayMs,
    bool? fallbackToSingleStream,
    bool? validateRangeConsistency,
    bool? preallocateFile,
  }) {
    return MultipartDownloadConfig(
      enabled: enabled ?? this.enabled,
      threadsPerTask: threadsPerTask ?? this.threadsPerTask,
      minFileSizeBytes: minFileSizeBytes ?? this.minFileSizeBytes,
      minChunkSizeBytes: minChunkSizeBytes ?? this.minChunkSizeBytes,
      maxChunkSizeBytes: maxChunkSizeBytes ?? this.maxChunkSizeBytes,
      probeStrategy: probeStrategy ?? this.probeStrategy,
      chunkMaxRetries: chunkMaxRetries ?? this.chunkMaxRetries,
      retryBaseDelayMs: retryBaseDelayMs ?? this.retryBaseDelayMs,
      retryMaxDelayMs: retryMaxDelayMs ?? this.retryMaxDelayMs,
      fallbackToSingleStream:
          fallbackToSingleStream ?? this.fallbackToSingleStream,
      validateRangeConsistency:
          validateRangeConsistency ?? this.validateRangeConsistency,
      preallocateFile: preallocateFile ?? this.preallocateFile,
    );
  }

  /// 将当前分片配置序列化为平台通道映射。
  ///
  /// Serializes this multipart configuration into a platform channel map.
  ///
  /// 返回 / Returns: 适用于平台通道传输的键值映射。/ A key-value map suitable for platform channel transport.
  Map<String, Object?> toMap() => <String, Object?>{
    'enabled': enabled,
    'threadsPerTask': threadsPerTask,
    'minFileSizeBytes': minFileSizeBytes,
    'minChunkSizeBytes': minChunkSizeBytes,
    'maxChunkSizeBytes': maxChunkSizeBytes,
    'probeStrategy': probeStrategy.wireValue,
    'chunkMaxRetries': chunkMaxRetries,
    'retryBaseDelayMs': retryBaseDelayMs,
    'retryMaxDelayMs': retryMaxDelayMs,
    'fallbackToSingleStream': fallbackToSingleStream,
    'validateRangeConsistency': validateRangeConsistency,
    'preallocateFile': preallocateFile,
  };

  /// 从平台通道映射反序列化 [MultipartDownloadConfig]。
  ///
  /// Deserializes a [MultipartDownloadConfig] from a platform channel map.
  ///
  /// - [map]：平台通道映射，为空时返回默认配置。/ Platform channel map; returns default config when null.
  /// 返回 / Returns: 反序列化后的 [MultipartDownloadConfig] 实例。/ The deserialized [MultipartDownloadConfig].
  factory MultipartDownloadConfig.fromMap(Map<Object?, Object?>? map) {
    if (map == null) {
      return const MultipartDownloadConfig();
    }
    return MultipartDownloadConfig(
      enabled: map['enabled'] as bool? ?? true,
      threadsPerTask: (map['threadsPerTask'] as num?)?.toInt() ?? 3,
      minFileSizeBytes:
          (map['minFileSizeBytes'] as num?)?.toInt() ?? (2 * 1024 * 1024),
      minChunkSizeBytes:
          (map['minChunkSizeBytes'] as num?)?.toInt() ?? (512 * 1024),
      maxChunkSizeBytes: (map['maxChunkSizeBytes'] as num?)?.toInt() ?? 0,
      probeStrategy: MultipartProbeStrategy.fromWire(
        map['probeStrategy'] as String?,
      ),
      chunkMaxRetries: (map['chunkMaxRetries'] as num?)?.toInt() ?? 3,
      retryBaseDelayMs: (map['retryBaseDelayMs'] as num?)?.toInt() ?? 500,
      retryMaxDelayMs: (map['retryMaxDelayMs'] as num?)?.toInt() ?? 5000,
      fallbackToSingleStream: map['fallbackToSingleStream'] as bool? ?? true,
      validateRangeConsistency:
          map['validateRangeConsistency'] as bool? ?? true,
      preallocateFile: map['preallocateFile'] as bool? ?? true,
    );
  }

  /// 比较两个 [MultipartDownloadConfig] 实例的字段值是否完全相等。
  ///
  /// Compares two [MultipartDownloadConfig] instances for value equality.
  ///
  /// - [other]：待比较的目标对象。/ The object to compare against.
  /// 返回 / Returns: 所有字段相等时返回 `true`。/ `true` if all fields match.
  @override
  bool operator ==(Object other) {
    if (identical(this, other)) return true;
    return other is MultipartDownloadConfig &&
        other.enabled == enabled &&
        other.threadsPerTask == threadsPerTask &&
        other.minFileSizeBytes == minFileSizeBytes &&
        other.minChunkSizeBytes == minChunkSizeBytes &&
        other.maxChunkSizeBytes == maxChunkSizeBytes &&
        other.probeStrategy == probeStrategy &&
        other.chunkMaxRetries == chunkMaxRetries &&
        other.retryBaseDelayMs == retryBaseDelayMs &&
        other.retryMaxDelayMs == retryMaxDelayMs &&
        other.fallbackToSingleStream == fallbackToSingleStream &&
        other.validateRangeConsistency == validateRangeConsistency &&
        other.preallocateFile == preallocateFile;
  }

  /// 计算与 [operator ==] 一致的哈希值。
  ///
  /// Computes a hash code consistent with [operator ==].
  @override
  int get hashCode => Object.hash(
    enabled,
    threadsPerTask,
    minFileSizeBytes,
    minChunkSizeBytes,
    maxChunkSizeBytes,
    probeStrategy,
    chunkMaxRetries,
    retryBaseDelayMs,
    retryMaxDelayMs,
    fallbackToSingleStream,
    validateRangeConsistency,
    preallocateFile,
  );

  /// 返回便于调试与日志输出的字符串表示。
  ///
  /// Returns a debug-friendly string representation of this configuration.
  @override
  String toString() =>
      'MultipartDownloadConfig(enabled: $enabled, threadsPerTask: $threadsPerTask, '
      'minFileSizeBytes: $minFileSizeBytes, minChunkSizeBytes: $minChunkSizeBytes, '
      'maxChunkSizeBytes: $maxChunkSizeBytes, probeStrategy: ${probeStrategy.wireValue}, '
      'chunkMaxRetries: $chunkMaxRetries, retryBaseDelayMs: $retryBaseDelayMs, '
      'retryMaxDelayMs: $retryMaxDelayMs, fallbackToSingleStream: $fallbackToSingleStream, '
      'validateRangeConsistency: $validateRangeConsistency, preallocateFile: $preallocateFile)';
}
