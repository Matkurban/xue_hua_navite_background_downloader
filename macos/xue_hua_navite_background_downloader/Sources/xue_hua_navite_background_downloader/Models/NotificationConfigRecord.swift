import Foundation

/// 单任务系统通知配置记录。
///
/// Per-task system notification configuration record.
struct NotificationConfigRecord {
  let enabled: Bool
  let title: String?
  let runningBody: String?
  let completedBody: String?
  let failedBody: String?
  let showProgress: Bool

  /// 从字典反序列化通知配置。
  ///
  /// Deserializes notification configuration from a dictionary.
  init(from map: [String: Any]?) {
    self.enabled = map?["enabled"] as? Bool ?? true
    self.title = map?["title"] as? String
    self.runningBody = map?["runningBody"] as? String
    self.completedBody = map?["completedBody"] as? String
    self.failedBody = map?["failedBody"] as? String
    self.showProgress = map?["showProgress"] as? Bool ?? true
  }

  /// 序列化为平台通道字典。
  ///
  /// Serializes to a platform channel dictionary.
  func toMap() -> [String: Any?] {
    [
      "enabled": enabled,
      "title": title,
      "runningBody": runningBody,
      "completedBody": completedBody,
      "failedBody": failedBody,
      "showProgress": showProgress,
    ]
  }
}

