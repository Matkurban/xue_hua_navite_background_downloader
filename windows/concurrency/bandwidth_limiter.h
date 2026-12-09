#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_BANDWIDTH_LIMITER_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_BANDWIDTH_LIMITER_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>

#include "concurrency/worker_control.h"

namespace xue_hua_navite_background_downloader {

/**
 * @brief 线程安全的令牌桶带宽限速器 / Thread-safe token-bucket bandwidth limiter.
 */
class BandwidthLimiter {
 public:
  explicit BandwidthLimiter(int64_t bytes_per_sec);
  void UpdateRate(int64_t new_rate);
  void Consume(int64_t bytes,
               const std::shared_ptr<WorkerControl>& control,
               const std::atomic<bool>& shutting_down,
               const std::atomic<bool>* abort_flag = nullptr);

 private:
  std::mutex mu_;
  std::atomic<int64_t> bytes_per_sec_{0};
  double available_tokens_ = 0.0;
  int64_t last_refill_ms_ = 0;
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_BANDWIDTH_LIMITER_H_
