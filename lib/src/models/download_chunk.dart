import 'enums/download_chunk_status.dart';

/// 单个下载分片的可观测状态快照模型。
///
/// Immutable observable snapshot representing the state and progress of a single download chunk.
class DownloadChunk {
  /// 创建 [DownloadChunk] 实例。
  ///
  /// Creates a [DownloadChunk] snapshot.
  ///
  /// - [index]：从 0 开始的分片序号。/ Zero-based chunk index.
  /// - [startByte]：分片起始字节偏移（含）。/ Inclusive start byte offset.
  /// - [endByte]：分片结束字节偏移（含）。/ Inclusive end byte offset.
  /// - [downloadedBytes]：该分片已下载的字节数，默认 `0`。/ Number of bytes downloaded for this chunk (defaults to `0`).
  /// - [status]：该分片的生命周期状态，默认 [DownloadChunkStatus.pending]。/ Lifecycle status of this chunk (defaults to [DownloadChunkStatus.pending]).
  /// - [retryCount]：该分片已执行的重试次数，默认 `0`。/ Number of retry attempts performed for this chunk (defaults to `0`).
  const DownloadChunk({
    required this.index,
    required this.startByte,
    required this.endByte,
    this.downloadedBytes = 0,
    this.status = DownloadChunkStatus.pending,
    this.retryCount = 0,
  });

  /// 从 0 开始的分片序号。
  ///
  /// Zero-based chunk index.
  final int index;

  /// 分片起始字节偏移（含）。
  ///
  /// Inclusive starting byte offset.
  final int startByte;

  /// 分片结束字节偏移（含）。
  ///
  /// Inclusive ending byte offset.
  final int endByte;

  /// 该分片已下载并写入磁盘的字节数。
  ///
  /// Number of bytes downloaded and written for this chunk.
  final int downloadedBytes;

  /// 该分片当前的生命周期状态。
  ///
  /// Current lifecycle status of this chunk.
  final DownloadChunkStatus status;

  /// 该分片已重试的次数。
  ///
  /// Number of retries attempted for this chunk.
  final int retryCount;

  /// 该分片的总字节长度（`endByte - startByte + 1`，区间无效时为 `0`）。
  ///
  /// Total byte length of this chunk (`endByte - startByte + 1`, or `0` if invalid).
  int get totalBytes => endByte >= startByte ? (endByte - startByte + 1) : 0;

  /// 该分片的归一化下载进度（`0.0` 到 `1.0`）。
  ///
  /// Normalized download progress for this chunk (`0.0` to `1.0`).
  double get progress =>
      totalBytes > 0 ? (downloadedBytes / totalBytes).clamp(0.0, 1.0) : 0.0;

  /// 该分片是否已完成下载。
  ///
  /// Whether this chunk has finished downloading.
  bool get isCompleted =>
      status == DownloadChunkStatus.completed ||
      (totalBytes > 0 && downloadedBytes >= totalBytes);

  /// 创建当前分片快照的副本并按需覆写指定字段。
  ///
  /// Returns a copy of this [DownloadChunk] with selectively overridden fields.
  ///
  /// - [index]：可选，分片序号。/ Optional override for zero-based chunk index.
  /// - [startByte]：可选，分片起始字节偏移（含）。/ Optional override for inclusive start byte offset.
  /// - [endByte]：可选，分片结束字节偏移（含）。/ Optional override for inclusive end byte offset.
  /// - [downloadedBytes]：可选，已下载字节数。/ Optional override for downloaded bytes.
  /// - [status]：可选，分片生命周期状态。/ Optional override for chunk lifecycle status.
  /// - [retryCount]：可选，分片已重试次数。/ Optional override for retry count.
  /// 返回 / Returns: 新的 [DownloadChunk] 实例。/ A new [DownloadChunk] instance.
  DownloadChunk copyWith({
    int? index,
    int? startByte,
    int? endByte,
    int? downloadedBytes,
    DownloadChunkStatus? status,
    int? retryCount,
  }) {
    return DownloadChunk(
      index: index ?? this.index,
      startByte: startByte ?? this.startByte,
      endByte: endByte ?? this.endByte,
      downloadedBytes: downloadedBytes ?? this.downloadedBytes,
      status: status ?? this.status,
      retryCount: retryCount ?? this.retryCount,
    );
  }

  /// 将当前分片状态序列化为平台通道映射。
  ///
  /// Serializes this chunk snapshot into a platform channel map.
  ///
  /// 返回 / Returns: 适用于平台通道传输的键值映射。/ A key-value map suitable for platform channel transport.
  Map<String, Object?> toMap() => <String, Object?>{
    'index': index,
    'startByte': startByte,
    'endByte': endByte,
    'downloadedBytes': downloadedBytes,
    'status': status.wireValue,
    'retryCount': retryCount,
  };

  /// 从平台通道映射反序列化 [DownloadChunk]。
  ///
  /// Deserializes a [DownloadChunk] from a platform channel map.
  ///
  /// - [map]：平台通道传回的分片映射。/ Chunk map received over the platform channel.
  /// 返回 / Returns: 解析后的 [DownloadChunk] 实例。/ The parsed [DownloadChunk].
  factory DownloadChunk.fromMap(Map<Object?, Object?> map) {
    return DownloadChunk(
      index: (map['index'] as num?)?.toInt() ?? 0,
      startByte: (map['startByte'] as num?)?.toInt() ?? 0,
      endByte: (map['endByte'] as num?)?.toInt() ?? -1,
      downloadedBytes: (map['downloadedBytes'] as num?)?.toInt() ?? 0,
      status: DownloadChunkStatus.fromWire(map['status'] as String?),
      retryCount: (map['retryCount'] as num?)?.toInt() ?? 0,
    );
  }

  /// 比较两个 [DownloadChunk] 实例的字段值是否完全相等。
  ///
  /// Compares two [DownloadChunk] instances for value equality.
  ///
  /// - [other]：待比较的目标对象。/ The object to compare against.
  /// 返回 / Returns: 所有字段相等时返回 `true`。/ `true` if all fields match.
  @override
  bool operator ==(Object other) {
    if (identical(this, other)) return true;
    return other is DownloadChunk &&
        other.index == index &&
        other.startByte == startByte &&
        other.endByte == endByte &&
        other.downloadedBytes == downloadedBytes &&
        other.status == status &&
        other.retryCount == retryCount;
  }

  /// 计算与 [operator ==] 一致的哈希值。
  ///
  /// Computes a hash code consistent with [operator ==].
  @override
  int get hashCode => Object.hash(
    index,
    startByte,
    endByte,
    downloadedBytes,
    status,
    retryCount,
  );

  /// 返回便于调试与日志输出的字符串表示。
  ///
  /// Returns a debug-friendly string representation of this chunk snapshot.
  @override
  String toString() =>
      'DownloadChunk(index: $index, range: $startByte-$endByte, '
      'downloadedBytes: $downloadedBytes/$totalBytes, status: ${status.wireValue}, '
      'retryCount: $retryCount)';
}
