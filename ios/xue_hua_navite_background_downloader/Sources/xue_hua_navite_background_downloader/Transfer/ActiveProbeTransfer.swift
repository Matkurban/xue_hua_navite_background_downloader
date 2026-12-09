import Foundation

/// 分片探测阶段活跃传输状态。
///
/// Active state for a multipart probe request (`HEAD` or `GET Range: bytes=0-0`).
final class ActiveProbeTransfer {
  let taskId: String
  let requestURL: URL
  let dataTask: URLSessionDataTask
  let mp: MultipartConfigRecord
  let isHeadProbe: Bool
  let allowResetOnChange: Bool
  var httpStatusCode: Int = 0
  var resolvedTotalBytes: Int64 = -1
  var eTag: String?
  var lastModified: String?
  var mimeType: String?
  var headSupportedRange: Bool = false
  var rangeGetSupported: Bool = false
  var rangeGetFailedUnsupported: Bool = false
  var stoppedIntentionally: Bool = false

  /// 创建探测传输对象。
  ///
  /// Creates an [ActiveProbeTransfer].
  init(
    taskId: String,
    requestURL: URL,
    dataTask: URLSessionDataTask,
    mp: MultipartConfigRecord,
    isHeadProbe: Bool,
    allowResetOnChange: Bool
  ) {
    self.taskId = taskId
    self.requestURL = requestURL
    self.dataTask = dataTask
    self.mp = mp
    self.isHeadProbe = isHeadProbe
    self.allowResetOnChange = allowResetOnChange
  }
}

