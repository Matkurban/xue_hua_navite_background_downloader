import Foundation

/// 原生分片下载配置记录（含边界钳位）。
///
/// Native multipart download configuration record with boundary clamping.
struct MultipartConfigRecord {
  let enabled: Bool
  let threadsPerTask: Int
  let minFileSizeBytes: Int64
  let minChunkSizeBytes: Int64
  let maxChunkSizeBytes: Int64
  let probeStrategy: String
  let chunkMaxRetries: Int
  let retryBaseDelayMs: Int64
  let retryMaxDelayMs: Int64
  let fallbackToSingleStream: Bool
  let validateRangeConsistency: Bool
  let preallocateFile: Bool

  /// 创建默认分片配置（默认开启、3 线程）。
  ///
  /// Creates default multipart configuration (`enabled = true`, `threadsPerTask = 3`).
  init() {
    self.init(from: nil)
  }

  /// 从字典反序列化并钳位分片配置。
  ///
  /// Parses and clamps a [MultipartConfigRecord] from a dictionary.
  ///
  /// - Parameter map: 原始配置字典 / Raw configuration dictionary.
  init(from map: [String: Any]?) {
    let baseDelay = max(Int64(100), (map?["retryBaseDelayMs"] as? NSNumber)?.int64Value ?? 500)
    let maxDelay = max(baseDelay, (map?["retryMaxDelayMs"] as? NSNumber)?.int64Value ?? 5000)
    self.enabled = map?["enabled"] as? Bool ?? true
    self.threadsPerTask = min(16, max(1, map?["threadsPerTask"] as? Int ?? 3))
    self.minFileSizeBytes = max(
      0, (map?["minFileSizeBytes"] as? NSNumber)?.int64Value ?? (2 * 1024 * 1024))
    self.minChunkSizeBytes = max(
      1, (map?["minChunkSizeBytes"] as? NSNumber)?.int64Value ?? (512 * 1024))
    self.maxChunkSizeBytes = max(0, (map?["maxChunkSizeBytes"] as? NSNumber)?.int64Value ?? 0)
    self.probeStrategy = map?["probeStrategy"] as? String ?? "rangeGet"
    self.chunkMaxRetries = max(0, map?["chunkMaxRetries"] as? Int ?? 3)
    self.retryBaseDelayMs = baseDelay
    self.retryMaxDelayMs = maxDelay
    self.fallbackToSingleStream = map?["fallbackToSingleStream"] as? Bool ?? true
    self.validateRangeConsistency = map?["validateRangeConsistency"] as? Bool ?? true
    self.preallocateFile = map?["preallocateFile"] as? Bool ?? true
  }

  /// 序列化为字典。
  ///
  /// Serializes this configuration to a dictionary.
  ///
  /// - Returns: 字典表示 / Dictionary representation.
  func toMap() -> [String: Any] {
    [
      "enabled": enabled,
      "threadsPerTask": threadsPerTask,
      "minFileSizeBytes": minFileSizeBytes,
      "minChunkSizeBytes": minChunkSizeBytes,
      "maxChunkSizeBytes": maxChunkSizeBytes,
      "probeStrategy": probeStrategy,
      "chunkMaxRetries": chunkMaxRetries,
      "retryBaseDelayMs": retryBaseDelayMs,
      "retryMaxDelayMs": retryMaxDelayMs,
      "fallbackToSingleStream": fallbackToSingleStream,
      "validateRangeConsistency": validateRangeConsistency,
      "preallocateFile": preallocateFile,
    ]
  }
}

