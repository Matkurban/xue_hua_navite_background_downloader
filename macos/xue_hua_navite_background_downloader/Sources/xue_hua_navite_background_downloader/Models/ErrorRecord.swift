import Foundation

/// 结构化下载错误记录。
///
/// Structured download error record.
struct ErrorRecord {
  let code: String
  let message: String
  let httpStatusCode: Int?
  let isRecoverable: Bool

  /// 创建错误记录。
  ///
  /// Creates an [ErrorRecord].
  init(code: String, message: String, httpStatusCode: Int?, isRecoverable: Bool) {
    self.code = code
    self.message = message
    self.httpStatusCode = httpStatusCode
    self.isRecoverable = isRecoverable
  }

  /// 从字典反序列化错误记录。
  ///
  /// Deserializes an [ErrorRecord] from a dictionary.
  init?(from map: [String: Any]?) {
    guard let map = map else { return nil }
    self.code = map["code"] as? String ?? "unknown_error"
    self.message = map["message"] as? String ?? "Unknown error"
    self.httpStatusCode = map["httpStatusCode"] as? Int
    self.isRecoverable = map["isRecoverable"] as? Bool ?? true
  }

  /// 序列化为平台通道字典。
  ///
  /// Serializes to a platform channel dictionary.
  func toMap() -> [String: Any?] {
    [
      "code": code,
      "message": message,
      "httpStatusCode": httpStatusCode,
      "isRecoverable": isRecoverable,
    ]
  }
}

