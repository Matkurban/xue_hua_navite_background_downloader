import Foundation
import UserNotifications

/// 系统通知安全访问与发送辅助工具（macOS 非 `.app` 环境下安全短路）。
///
/// Safe system notification helper that guards `UNUserNotificationCenter.current()` on macOS
/// when running outside a `.app` bundle (e.g., CLI tools or unit test runners).
enum DownloadNotificationHelper {
  /// 当前进程环境是否支持安全访问 `UNUserNotificationCenter.current()`。
  ///
  /// Whether `UNUserNotificationCenter.current()` can be safely accessed in the current process.
  static var isAvailable: Bool {
    #if os(macOS)
      return Bundle.main.bundleURL.pathExtension == "app" && Bundle.main.bundleIdentifier != nil
    #else
      return true
    #endif
  }

  /// 在支持的环境下绑定通知代理并保存原有代理。
  ///
  /// Installs [delegate] as the notification center delegate when supported.
  static func installDelegateIfSupported(
    _ delegate: UNUserNotificationCenterDelegate,
    savingPrevious: (UNUserNotificationCenterDelegate?) -> Void
  ) {
    guard isAvailable else { return }
    let center = UNUserNotificationCenter.current()
    if center.delegate !== delegate {
      savingPrevious(center.delegate)
      center.delegate = delegate
    }
  }

  /// 请求系统通知权限（不支持环境直接回调 `false`）。
  ///
  /// Requests notification authorization, returning `false` immediately when unavailable.
  static func requestAuthorization(completion: @escaping (Bool) -> Void) {
    guard isAvailable else {
      DispatchQueue.main.async { completion(false) }
      return
    }
    UNUserNotificationCenter.current().requestAuthorization(
      options: [.alert, .sound, .badge]
    ) { granted, _ in
      DispatchQueue.main.async {
        completion(granted)
      }
    }
  }

  /// 根据任务状态发送完成或失败系统通知。
  ///
  /// Posts a completion or failure notification when enabled and supported.
  static func postIfNeeded(enableNotifications: Bool, for record: TaskRecord) {
    guard isAvailable, enableNotifications, record.notificationConfig.enabled else { return }
    let content = UNMutableNotificationContent()
    content.title =
      (record.notificationConfig.title?.isEmpty == false)
      ? record.notificationConfig.title!
      : record.fileName

    switch record.status {
    case "completed":
      let tpl = record.notificationConfig.completedBody ?? "Download complete: {fileName}"
      content.body = tpl.replacingOccurrences(of: "{fileName}", with: record.fileName)
      content.sound = .default
    case "failed":
      let tpl = record.notificationConfig.failedBody ?? "Download failed: {fileName}"
      content.body = tpl.replacingOccurrences(of: "{fileName}", with: record.fileName)
    default:
      return
    }

    let request = UNNotificationRequest(
      identifier: "xue_hua_dl_\(record.taskId)",
      content: content,
      trigger: nil
    )
    UNUserNotificationCenter.current().add(request, withCompletionHandler: nil)
  }
}
