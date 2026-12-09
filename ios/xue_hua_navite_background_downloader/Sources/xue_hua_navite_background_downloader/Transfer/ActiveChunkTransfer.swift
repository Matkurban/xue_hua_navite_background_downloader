import Foundation

/// 单个活跃分片传输状态。
///
/// Active state for an individual chunk `URLSessionDataTask`.
final class ActiveChunkTransfer {
  let taskId: String
  let context: MultipartSessionContext
  let chunk: ChunkRecord
  let dataTask: URLSessionDataTask
  let requestedStart: Int64
  var httpStatusCode: Int = 0
  var remoteChanged: Bool = false
  var rangeNotSupported: Bool = false
  var stoppedIntentionally: Bool = false
  var writeError: String?

  /// 创建单分片传输对象。
  ///
  /// Creates an [ActiveChunkTransfer].
  ///
  /// - Parameters:
  ///   - taskId: 所属任务 ID / Parent task identifier.
  ///   - context: 所属分片协调上下文 / Owning [MultipartSessionContext].
  ///   - chunk: 目标分片状态记录 / Target [ChunkRecord].
  ///   - dataTask: 底层会话数据任务 / Underlying `URLSessionDataTask`.
  ///   - requestedStart: 本次 Range 请求的期望起始偏移 / Expected start byte offset requested.
  init(
    taskId: String,
    context: MultipartSessionContext,
    chunk: ChunkRecord,
    dataTask: URLSessionDataTask,
    requestedStart: Int64
  ) {
    self.taskId = taskId
    self.context = context
    self.chunk = chunk
    self.dataTask = dataTask
    self.requestedStart = requestedStart
  }
}

