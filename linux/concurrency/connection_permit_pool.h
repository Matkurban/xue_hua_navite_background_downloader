#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_CONNECTION_PERMIT_POOL_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_CONNECTION_PERMIT_POOL_H_

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

/**
 * @brief 可中断的全局 HTTP 连接许可池 / Interruptible global HTTP connection permit pool.
 */
class ConnectionPermitPool {
 public:
  explicit ConnectionPermitPool(int initial_max)
      : max_permits_(std::clamp(initial_max, 1, 64)) {}

  /** @brief 更新全局连接上限 / Updates maximum concurrent permits. */
  void UpdateMaxPermits(int new_max) {
    {
      std::lock_guard<std::mutex> lock(mu_);
      max_permits_ = std::clamp(new_max, 1, 64);
    }
    cv_.notify_all();
  }

  /** @brief 申请连接许可，每 50ms 响应停止标志 / Acquires a permit polling stop flags every 50ms. */
  bool Acquire(const std::atomic<bool>& stop_flag,
               const std::atomic<bool>& shutting_down,
               const std::atomic<bool>* abort_flag = nullptr) {
    std::unique_lock<std::mutex> lock(mu_);
    while (in_use_ >= max_permits_) {
      if (stop_flag.load() || shutting_down.load() ||
          (abort_flag && abort_flag->load())) {
        return false;
      }
      cv_.wait_for(lock, std::chrono::milliseconds(50));
    }
    if (stop_flag.load() || shutting_down.load() ||
        (abort_flag && abort_flag->load())) {
      return false;
    }
    ++in_use_;
    return true;
  }

  /** @brief 归还连接许可 / Releases one permit. */
  void Release() {
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (in_use_ > 0) --in_use_;
    }
    cv_.notify_all();
  }

 private:
  std::mutex mu_;
  std::condition_variable cv_;
  int max_permits_ = 12;
  int in_use_ = 0;
};


#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_CONNECTION_PERMIT_POOL_H_
