import Darwin
import Foundation

/// 基于 POSIX `pwrite` 与 `pthread_rwlock_t` 的线程安全随机偏移文件写入器。
///
/// Thread-safe positional file writer using POSIX `pwrite` protected by `pthread_rwlock_t`
/// (concurrent writes hold the read lock; `close()` holds the write lock to prevent `EBADF` races).
final class PositionalFileWriter {
  private var fd: Int32 = -1
  private var isClosed: Bool = false
  private var rwlock = pthread_rwlock_t()

  /// 以读写模式打开或创建目标文件。
  ///
  /// Opens or creates the file at [path] for positional read/write access.
  ///
  /// - Parameter path: 文件绝对路径 / Absolute file path.
  init?(path: String) {
    let opened = Darwin.open(path, O_RDWR | O_CREAT, S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH)
    if opened < 0 {
      return nil
    }
    self.fd = opened
    pthread_rwlock_init(&rwlock, nil)
  }

  deinit {
    close()
    pthread_rwlock_destroy(&rwlock)
  }

  /// 预分配文件大小至 [totalBytes]。
  ///
  /// Preallocates the underlying file to [totalBytes] via `ftruncate`.
  ///
  /// - Parameter totalBytes: 目标字节长度 / Target file length in bytes.
  /// - Returns: 成功返回 `true` / `true` on success.
  func preallocate(totalBytes: Int64) -> Bool {
    pthread_rwlock_wrlock(&rwlock)
    defer { pthread_rwlock_unlock(&rwlock) }
    guard !isClosed && fd >= 0 else { return false }
    return Darwin.ftruncate(fd, off_t(totalBytes)) == 0
  }

  /// 将 [data] 并发写入到文件的绝对偏移 [offset] 处。
  ///
  /// Writes [data] at absolute [offset] using `pwrite` under a shared read lock.
  ///
  /// - Parameters:
  ///   - data: 待写入字节数据 / Bytes to write.
  ///   - offset: 文件绝对起始偏移 / Absolute byte offset.
  /// - Returns: 全部写入成功返回 `true` / `true` if all bytes were written.
  func write(data: Data, at offset: Int64) -> Bool {
    pthread_rwlock_rdlock(&rwlock)
    defer { pthread_rwlock_unlock(&rwlock) }
    guard !isClosed && fd >= 0 else { return false }
    if data.isEmpty { return true }
    return data.withUnsafeBytes { rawBuf -> Bool in
      guard let basePtr = rawBuf.baseAddress else { return false }
      var writtenTotal = 0
      let totalCount = data.count
      while writtenTotal < totalCount {
        let res = Darwin.pwrite(
          fd,
          basePtr.advanced(by: writtenTotal),
          totalCount - writtenTotal,
          off_t(offset + Int64(writtenTotal))
        )
        if res < 0 {
          if errno == EINTR { continue }
          return false
        }
        writtenTotal += res
      }
      return true
    }
  }

  /// 等待在途写入全部完成后刷新并安全关闭文件描述符。
  ///
  /// Waits for in-flight writes under the write lock, flushes, and closes the file descriptor.
  func close() {
    pthread_rwlock_wrlock(&rwlock)
    defer { pthread_rwlock_unlock(&rwlock) }
    if !isClosed && fd >= 0 {
      _ = Darwin.fsync(fd)
      _ = Darwin.close(fd)
      fd = -1
      isClosed = true
    }
  }
}

