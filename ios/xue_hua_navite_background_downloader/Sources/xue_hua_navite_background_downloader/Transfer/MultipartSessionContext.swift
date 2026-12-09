import Foundation

/// 单任务多线程分片下载协调上下文。
///
/// Coordinator context managing all concurrent chunks for a single multipart task.
final class MultipartSessionContext {
  let taskId: String
  let savePath: String
  let mp: MultipartConfigRecord
  let state: SidecarMetadata
  let writer: PositionalFileWriter
  var pendingChunkIndices: [Int]
  let allowResetOnChange: Bool
  let taskThrottle: TokenBucketThrottle?
  var activeChunkTasks: [Int: ActiveChunkTransfer] = [:]
  var pendingPermitCount: Int = 0
  var totalDownloaded: Int64
  var lastEmitBytes: Int64
  var lastEmitMs: Int64
  var lastMetaFlushBytes: Int64
  var lastMetaFlushMs: Int64
  var smoothedSpeed: Double = 0.0
  var aborted: Bool = false

  /// 创建分片会话上下文。
  ///
  /// Creates a [MultipartSessionContext].
  ///
  /// - Parameters:
  ///   - taskId: 任务 ID / Task identifier.
  ///   - savePath: 目标保存路径 / Final save path.
  ///   - mp: 生效的分片配置 / Effective [MultipartConfigRecord].
  ///   - state: 分片元数据状态 / [SidecarMetadata] state.
  ///   - writer: 线程安全定位写入器 / [PositionalFileWriter] instance.
  ///   - pendingChunkIndices: 待派发分片索引队列 / Pending chunk indices.
  ///   - allowResetOnChange: 远端变更时是否允许自动重置 / Whether auto-reset is allowed on remote change.
  ///   - initialDownloaded: 已下载初始字节数 / Initial downloaded byte count.
  ///   - taskThrottle: 可选单任务限速器 / Optional per-task throttle.
  init(
    taskId: String,
    savePath: String,
    mp: MultipartConfigRecord,
    state: SidecarMetadata,
    writer: PositionalFileWriter,
    pendingChunkIndices: [Int],
    allowResetOnChange: Bool,
    initialDownloaded: Int64,
    taskThrottle: TokenBucketThrottle?
  ) {
    self.taskId = taskId
    self.savePath = savePath
    self.mp = mp
    self.state = state
    self.writer = writer
    self.pendingChunkIndices = pendingChunkIndices
    self.allowResetOnChange = allowResetOnChange
    self.totalDownloaded = initialDownloaded
    self.lastEmitBytes = initialDownloaded
    let now = Int64(Date().timeIntervalSince1970 * 1000.0)
    self.lastEmitMs = now
    self.lastMetaFlushBytes = initialDownloaded
    self.lastMetaFlushMs = now
    self.taskThrottle = taskThrottle
  }
}

