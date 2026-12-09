import Foundation

/// 单个下载分片的状态记录。
///
/// Mutable state record for an individual download chunk.
final class ChunkRecord {
  let index: Int
  let startByte: Int64
  let endByte: Int64
  var downloadedBytes: Int64
  var status: String
  var retryCount: Int

  /// 分片总字节数 / Total byte length of this chunk.
  var totalBytes: Int64 { endByte >= startByte ? (endByte - startByte + 1) : 0 }

  /// 分片是否已完成 / Whether this chunk is completed.
  var isCompleted: Bool {
    status == "completed" || (totalBytes > 0 && downloadedBytes >= totalBytes)
  }

  /// 创建分片记录。
  ///
  /// Creates a [ChunkRecord].
  init(
    index: Int,
    startByte: Int64,
    endByte: Int64,
    downloadedBytes: Int64,
    status: String,
    retryCount: Int
  ) {
    self.index = index
    self.startByte = startByte
    self.endByte = endByte
    self.downloadedBytes = downloadedBytes
    self.status = status
    self.retryCount = retryCount
  }

  /// 从字典反序列化分片记录。
  ///
  /// Deserializes a [ChunkRecord] from a dictionary.
  ///
  /// - Parameter map: 原始字典 / Raw dictionary.
  convenience init(from map: [String: Any]) {
    self.init(
      index: map["index"] as? Int ?? 0,
      startByte: (map["startByte"] as? NSNumber)?.int64Value ?? 0,
      endByte: (map["endByte"] as? NSNumber)?.int64Value ?? -1,
      downloadedBytes: max(0, (map["downloadedBytes"] as? NSNumber)?.int64Value ?? 0),
      status: map["status"] as? String ?? "pending",
      retryCount: max(0, map["retryCount"] as? Int ?? 0)
    )
  }

  /// 复制当前分片记录快照。
  ///
  /// Returns a deep copy of this [ChunkRecord].
  ///
  /// - Returns: 新的分片记录副本 / Copied [ChunkRecord].
  func copy() -> ChunkRecord {
    ChunkRecord(
      index: index,
      startByte: startByte,
      endByte: endByte,
      downloadedBytes: downloadedBytes,
      status: status,
      retryCount: retryCount
    )
  }

  /// 序列化为平台通道字典。
  ///
  /// Serializes this chunk to a dictionary.
  ///
  /// - Returns: 字典表示 / Dictionary representation.
  func toMap() -> [String: Any] {
    [
      "index": index,
      "startByte": startByte,
      "endByte": endByte,
      "downloadedBytes": downloadedBytes,
      "status": status,
      "retryCount": retryCount,
    ]
  }
}

