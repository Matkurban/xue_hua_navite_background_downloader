#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_CONNECTION_PERMIT_POOL_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_CONNECTION_PERMIT_POOL_H_

#include <atomic>
#include <condition_variable>
#include <mutex>

namespace xue_hua_linux_downloader {

/**
 * @brief 可中断的全局 HTTP 连接许可池 / Interruptible global HTTP connection permit pool.
 */
class ConnectionPermitPool {
 public:
  explicit ConnectionPermitPool(int initial_max);

  /** @brief 更新全局连接上限 / Updates maximum concurrent permits. */
  void UpdateMaxPermits(int new_max);

  /** @brief 申请连接许可，每 50ms 响应停止标志 / Acquires a permit polling stop flags every 50ms. */
  bool Acquire(const std::atomic<bool>& stop_flag,
               const std::atomic<bool>& shutting_down,
               const std::atomic<bool>* abort_flag = nullptr);

  /** @brief 归还连接许可 / Releases one permit. */
  void Release();

 private:
  std::mutex mu_;
  std::condition_variable cv_;
  int max_permits_ = 12;
  int in_use_ = 0;
};

}  // namespace xue_hua_linux_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_CONNECTION_PERMIT_POOL_H_
