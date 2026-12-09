import Foundation

/// 文件名清洗、冲突路径解析、HTTP 校验头选择与原子落盘辅助工具。
///
/// File naming sanitization, conflict-safe destination resolution, HTTP validator selection,
/// cross-origin redirect header sanitization, and atomic file finalization helpers.
enum DownloadFileHelper {
  /// 清洗文件名：移除控制字符（`< 0x20` 与 `0x7F`）、替换非法路径字符，拒绝 `.` / `..` / 空串。
  ///
  /// Sanitizes a raw file name by stripping ASCII control characters, replacing illegal
  /// path characters, and rejecting empty / `.` / `..` segments.
  static func sanitizeFileName(_ name: String) -> String {
    var scalars = String.UnicodeScalarView()
    let illegalChars = CharacterSet(charactersIn: "\\/:*?\"<>|")
    for scalar in name.unicodeScalars {
      if scalar.value < 0x20 || scalar.value == 0x7F {
        continue
      }
      if illegalChars.contains(scalar) {
        scalars.append("_")
      } else {
        scalars.append(scalar)
      }
    }
    let cleaned = String(scalars).trimmingCharacters(in: .whitespacesAndNewlines)
    if cleaned.isEmpty || cleaned == "." || cleaned == ".." {
      return "download_\(Int64(Date().timeIntervalSince1970 * 1000.0)).bin"
    }
    return cleaned
  }

  /// 从 URL 推断安全文件名。
  ///
  /// Infers a sanitized file name from [urlString].
  static func inferFileName(from urlString: String) -> String {
    if let url = URL(string: urlString) {
      let last = url.lastPathComponent
      if !last.isEmpty && last != "/" && last != "." && last != ".." {
        return sanitizeFileName(last)
      }
    }
    return "download_\(Int64(Date().timeIntervalSince1970 * 1000.0)).bin"
  }

  /// 校验目标路径在规范化后严格位于目标目录内；若越界则回退到安全文件名。
  ///
  /// Ensures the standardized destination path stays strictly inside [dir].
  static func safeChildURL(in dir: URL, fileName: String) -> URL {
    let baseDir = dir.standardizedFileURL
    let candidate = baseDir.appendingPathComponent(fileName, isDirectory: false).standardizedFileURL
    let basePath = baseDir.path.hasSuffix("/") ? baseDir.path : baseDir.path + "/"
    if candidate.path.hasPrefix(basePath) && candidate.path != baseDir.path {
      return candidate
    }
    let fallback = "download_\(Int64(Date().timeIntervalSince1970 * 1000.0)).bin"
    return baseDir.appendingPathComponent(fallback, isDirectory: false).standardizedFileURL
  }

  /// 按冲突策略解析目标文件路径；`uniqueName` 统一检查成品、`.part`、`.part.meta` 与并发占用路径。
  ///
  /// Resolves the destination URL according to [conflictResolution]. For `uniqueName`,
  /// checks the initial name and all numbered candidates against existing final files,
  /// `.part`, `.part.meta`, and case-insensitive [reservedPaths] held by active/non-terminal tasks.
  static func resolveDestinationURL(
    dir: URL,
    fileName: String,
    conflictResolution: String,
    reservedPaths: Set<String>
  ) -> URL {
    let safeName = sanitizeFileName(fileName)
    let initial = safeChildURL(in: dir, fileName: safeName)
    if conflictResolution != "uniqueName" {
      return initial
    }
    if !hasPathConflict(candidate: initial, reservedPaths: reservedPaths) {
      return initial
    }
    let ext = initial.pathExtension
    let base = initial.deletingPathExtension().lastPathComponent
    var counter = 1
    while true {
      let candidateName = ext.isEmpty ? "\(base) (\(counter))" : "\(base) (\(counter)).\(ext)"
      let candidate = safeChildURL(in: dir, fileName: candidateName)
      if !hasPathConflict(candidate: candidate, reservedPaths: reservedPaths) {
        return candidate
      }
      counter += 1
    }
  }

  /// 判断候选路径是否与磁盘文件、临时文件或并发任务保留路径冲突。
  ///
  /// Checks whether [candidate] conflicts with on-disk files or [reservedPaths].
  static func hasPathConflict(candidate: URL, reservedPaths: Set<String>) -> Bool {
    let path = candidate.path
    let normalized = candidate.standardizedFileURL.path.lowercased()
    if reservedPaths.contains(normalized) {
      return true
    }
    let fm = FileManager.default
    return fm.fileExists(atPath: path)
      || fm.fileExists(atPath: path + ".part")
      || fm.fileExists(atPath: path + ".part.meta")
  }

  /// 选择符合 RFC 9110 的 `If-Range` 强校验头（拒绝弱 ETag `W/` 并回退至 `Last-Modified`）。
  ///
  /// Selects an RFC 9110-compliant `If-Range` validator, rejecting weak ETags (`W/` or `w/`)
  /// and falling back to [lastModified].
  static func selectIfRangeValidator(eTag: String?, lastModified: String?) -> String? {
    if let rawTag = eTag?.trimmingCharacters(in: .whitespacesAndNewlines), !rawTag.isEmpty {
      let upper = rawTag.uppercased()
      if !upper.hasPrefix("W/") {
        return rawTag
      }
    }
    if let lm = lastModified?.trimmingCharacters(in: .whitespacesAndNewlines), !lm.isEmpty {
      return lm
    }
    return nil
  }

  /// 跨域重定向时剥离敏感鉴权头（`Authorization`、`Cookie`、`Proxy-Authorization`）。
  ///
  /// Strips sensitive credentials when an HTTP redirect crosses origins (scheme, host, or port).
  static func stripSensitiveHeadersIfCrossOrigin(
    originalURL: URL?,
    redirectRequest: URLRequest
  ) -> URLRequest {
    guard let src = originalURL, let dst = redirectRequest.url else {
      return redirectRequest
    }
    let sameScheme = src.scheme?.lowercased() == dst.scheme?.lowercased()
    let sameHost = src.host?.lowercased() == dst.host?.lowercased()
    let srcPort = src.port ?? (src.scheme?.lowercased() == "https" ? 443 : 80)
    let dstPort = dst.port ?? (dst.scheme?.lowercased() == "https" ? 443 : 80)
    if sameScheme && sameHost && srcPort == dstPort {
      return redirectRequest
    }
    var sanitized = redirectRequest
    sanitized.setValue(nil, forHTTPHeaderField: "Authorization")
    sanitized.setValue(nil, forHTTPHeaderField: "Cookie")
    sanitized.setValue(nil, forHTTPHeaderField: "Proxy-Authorization")
    return sanitized
  }

  /// 原子将 `.part` 文件替换或移动为最终目标文件。
  ///
  /// Atomically replaces [destURL] with [partURL] when [destURL] already exists,
  /// otherwise moves [partURL] into place.
  static func replaceOrMoveItem(from partURL: URL, to destURL: URL) throws {
    let fm = FileManager.default
    if fm.fileExists(atPath: destURL.path) {
      _ = try fm.replaceItemAt(destURL, withItemAt: partURL)
    } else {
      try fm.moveItem(at: partURL, to: destURL)
    }
  }
}
