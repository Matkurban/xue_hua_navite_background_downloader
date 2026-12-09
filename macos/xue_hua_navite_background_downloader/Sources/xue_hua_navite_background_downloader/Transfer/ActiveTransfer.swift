import Foundation

/// 单流活跃传输状态。
///
/// Active state for a single-stream `URLSessionDataTask`.
final class ActiveTransfer {
  let taskId: String
  let generation: UInt64
  let dataTask: URLSessionDataTask
  let requestedOffset: Int64
  let taskThrottle: TokenBucketThrottle?
  var fileHandle: FileHandle?
  var currentBytes: Int64 = 0
  var lastEmitBytes: Int64 = 0
  var lastEmitMs: Int64 = 0
  var smoothedSpeed: Double = 0.0
  var httpStatusCode: Int = 0
  var stoppedIntentionally: Bool = false
  var writeError: String?
  var insufficientStorage: Bool = false

  /// 创建单流传输状态对象。
  ///
  /// Creates an [ActiveTransfer] tracker.
  ///
  /// - Parameters:
  ///   - taskId: 任务 ID / Task identifier.
  ///   - generation: 任务代数标识 / Monotonic task generation token.
  ///   - dataTask: 底层数据任务 / Underlying `URLSessionDataTask`.
  ///   - requestedOffset: 断点续传起始偏移 / Requested resume offset.
  ///   - taskThrottle: 可选单任务限速器 / Optional per-task throttle.
  init(
    taskId: String,
    generation: UInt64,
    dataTask: URLSessionDataTask,
    requestedOffset: Int64,
    taskThrottle: TokenBucketThrottle?
  ) {
    self.taskId = taskId
    self.generation = generation
    self.dataTask = dataTask
    self.requestedOffset = requestedOffset
    self.taskThrottle = taskThrottle
  }
}
