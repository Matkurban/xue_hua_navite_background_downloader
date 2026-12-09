import Foundation

/// `.part.meta` Sidecar 分片元数据持久化结构。
///
/// Sidecar `.part.meta` structure storing chunk ranges and checkpoints.
final class SidecarMetadata {
  let version: Int
  let url: String
  let totalBytes: Int64
  let eTag: String?
  let lastModified: String?
  let chunks: [ChunkRecord]

  /// 创建 Sidecar 元数据实例。
  ///
  /// Creates a [SidecarMetadata] instance.
  init(
    version: Int,
    url: String,
    totalBytes: Int64,
    eTag: String?,
    lastModified: String?,
    chunks: [ChunkRecord]
  ) {
    self.version = version
    self.url = url
    self.totalBytes = totalBytes
    self.eTag = eTag
    self.lastModified = lastModified
    self.chunks = chunks
  }

  /// 从 JSON 字典反序列化 Sidecar 元数据。
  ///
  /// Deserializes [SidecarMetadata] from a JSON dictionary.
  ///
  /// - Parameter map: 原始 JSON 字典 / Raw JSON dictionary.
  convenience init(from map: [String: Any]) {
    let rawChunks = map["chunks"] as? [[String: Any]] ?? []
    self.init(
      version: map["version"] as? Int ?? 1,
      url: map["url"] as? String ?? "",
      totalBytes: (map["totalBytes"] as? NSNumber)?.int64Value ?? -1,
      eTag: map["eTag"] as? String,
      lastModified: map["lastModified"] as? String,
      chunks: rawChunks.map { ChunkRecord(from: $0) }
    )
  }

  /// 校验元数据是否与目标 URL 匹配且区间连续覆盖 `[0, totalBytes - 1]`。
  ///
  /// Validates URL match and contiguous chunk coverage of `[0, totalBytes - 1]`.
  ///
  /// - Parameter expectedUrl: 期望下载 URL / Expected download URL.
  /// - Returns: 合法返回 `true` / `true` if valid.
  func isValid(for expectedUrl: String) -> Bool {
    guard url == expectedUrl && totalBytes > 0 && !chunks.isEmpty else { return false }
    var expectedStart: Int64 = 0
    for (i, c) in chunks.enumerated() {
      if c.index != i { return false }
      if c.startByte != expectedStart || c.endByte < c.startByte { return false }
      if c.downloadedBytes < 0 || c.downloadedBytes > c.totalBytes { return false }
      expectedStart = c.endByte + 1
    }
    return expectedStart == totalBytes
  }

  /// 序列化为 JSON 字典。
  ///
  /// Serializes this metadata to a JSON-compatible dictionary.
  ///
  /// - Returns: JSON 字典 / JSON dictionary.
  func toMap() -> [String: Any] {
    var dict: [String: Any] = [
      "version": version,
      "url": url,
      "totalBytes": totalBytes,
      "chunkCount": chunks.count,
      "chunks": chunks.map { $0.toMap() },
    ]
    if let eTag = eTag { dict["eTag"] = eTag }
    if let lastModified = lastModified { dict["lastModified"] = lastModified }
    return dict
  }
}

