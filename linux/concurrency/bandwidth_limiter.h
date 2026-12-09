#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_BANDWIDTH_LIMITER_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_BANDWIDTH_LIMITER_H_

#include <atomic>
#include <cstdint>
#include <mutex>

namespace xue_hua_linux_downloader {

/**
 * @brief 线程安全的令牌桶带宽限速器 / Thread-safe token-bucket bandwidth limiter.
 */
class BandwidthLimiter {
 public:
  explicit BandwidthLimiter(int64_t bytes_per_sec);

  /** @brief 更新限速速率（字节/秒，0 表示不限速） / Updates rate limit in bytes/sec. */
  void UpdateRate(int64_t new_rate);

  /** @brief 消费令牌并在超限时短时间片休眠 / Consumes tokens and sleeps interruptibly when throttled. */
  void Consume(int64_t bytes,
               const std::atomic<bool>& stop_flag,
               const std::atomic<bool>& shutting_down,
               const std::atomic<bool>* abort_flag = nullptr);

 private:
  static void SleepInterruptibly(int64_t total_ms,
                                 const std::atomic<bool>& stop_flag,
                                 const std::atomic<bool>& shutting_down,
                                 const std::atomic<bool>* abort_flag);

  std::mutex mu_;
  std::atomic<int64_t> bytes_per_sec_{0};
  double available_tokens_ = 0.0;
  int64_t last_refill_ms_ = 0;
};

}  // namespace xue_hua_linux_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_BANDWIDTH_LIMITER_H_
