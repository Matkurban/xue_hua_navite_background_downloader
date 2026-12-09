import Foundation

/// 非阻塞令牌桶带宽限速器，返回建议挂起时长以配合 `URLSessionDataTask.suspend()` 使用。
///
/// Non-blocking token-bucket bandwidth throttle returning a suspend duration for `URLSessionDataTask`.
final class TokenBucketThrottle {
  private var bytesPerSecond: Int64
  private var availableTokens: Double
  private var lastRefillTime: TimeInterval

  /// 创建令牌桶限速器。
  ///
  /// Creates a token bucket throttle with [bytesPerSecond] (`0` disables throttling).
  ///
  /// - Parameter bytesPerSecond: 速率上限（字节/秒） / Rate limit in bytes per second.
  init(bytesPerSecond: Int64) {
    self.bytesPerSecond = max(0, bytesPerSecond)
    self.availableTokens = Double(self.bytesPerSecond)
    self.lastRefillTime = ProcessInfo.processInfo.systemUptime
  }

  /// 更新限速阈值（字节/秒）。
  ///
  /// Updates the bandwidth limit in bytes per second.
  ///
  /// - Parameter newRate: 新速率上限 / New rate limit (`0` for unlimited).
  func updateRate(_ newRate: Int64) {
    bytesPerSecond = max(0, newRate)
    availableTokens = Double(bytesPerSecond)
    lastRefillTime = ProcessInfo.processInfo.systemUptime
  }

  /// 消费指定字节数并返回需要暂停的秒数（`0.0` 表示无需限速）。
  ///
  /// Consumes [bytes] tokens and returns the delay in seconds required before resuming reads.
  ///
  /// - Parameter bytes: 本次接收字节数 / Number of bytes received.
  /// - Returns: 需挂起等待的秒数 / Delay in seconds (`0.0` if within budget).
  func consume(bytes: Int64) -> TimeInterval {
    guard bytesPerSecond > 0 && bytes > 0 else { return 0.0 }
    let now = ProcessInfo.processInfo.systemUptime
    let elapsed = max(0.0, now - lastRefillTime)
    lastRefillTime = now
    availableTokens = min(Double(bytesPerSecond), availableTokens + elapsed * Double(bytesPerSecond))
    availableTokens -= Double(bytes)
    if availableTokens < 0.0 {
      return (-availableTokens) / Double(bytesPerSecond)
    }
    return 0.0
  }
}

