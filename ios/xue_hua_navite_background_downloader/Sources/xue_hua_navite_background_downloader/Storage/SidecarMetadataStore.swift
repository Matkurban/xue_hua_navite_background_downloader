import Foundation

/// 分片元数据 Sidecar（`.part.meta`）读写与清理工具。
///
/// Atomic read/write/cleanup helper for multipart sidecar metadata files (`.part.meta`).
enum SidecarMetadataStore {
  /// 原子写入分片元数据 Sidecar 文件（`<savePath>.part.meta`）。
  ///
  /// Atomically writes [meta] to `<savePath>.part.meta`.
  static func write(savePath: String, meta: SidecarMetadata) {
    let metaURL = URL(fileURLWithPath: savePath + ".part.meta")
    let tmpURL = URL(fileURLWithPath: savePath + ".part.meta.tmp")
    guard let data = try? JSONSerialization.data(withJSONObject: meta.toMap(), options: []) else {
      return
    }
    do {
      try data.write(to: tmpURL, options: .atomic)
      if FileManager.default.fileExists(atPath: metaURL.path) {
        _ = try FileManager.default.replaceItemAt(metaURL, withItemAt: tmpURL)
      } else {
        try FileManager.default.moveItem(at: tmpURL, to: metaURL)
      }
    } catch {
      try? FileManager.default.removeItem(at: tmpURL)
    }
  }

  /// 读取并解析分片元数据 Sidecar 文件。
  ///
  /// Reads and parses `<savePath>.part.meta` if present and valid.
  static func read(savePath: String) -> SidecarMetadata? {
    let metaURL = URL(fileURLWithPath: savePath + ".part.meta")
    guard let data = try? Data(contentsOf: metaURL),
      let map = try? JSONSerialization.jsonObject(with: data) as? [String: Any]
    else {
      return nil
    }
    return SidecarMetadata(from: map)
  }

  /// 删除分片 Sidecar 元数据及临时文件。
  ///
  /// Removes `.part.meta` and `.part.meta.tmp` files associated with [savePath].
  static func delete(savePath: String) {
    try? FileManager.default.removeItem(atPath: savePath + ".part.meta")
    try? FileManager.default.removeItem(atPath: savePath + ".part.meta.tmp")
  }
}
