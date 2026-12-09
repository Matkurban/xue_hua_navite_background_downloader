#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_CONNECTION_PERMIT_POOL_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_CONNECTION_PERMIT_POOL_H_

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>

#include "concurrency/worker_control.h"

namespace xue_hua_navite_background_downloader {

/**
 * @brief 可中断的全局 HTTP 连接许可池 / Interruptible global HTTP connection permit pool.
 */
class ConnectionPermitPool {
 public:
  explicit ConnectionPermitPool(int initial_max);
  void UpdateMaxPermits(int new_max);
  bool Acquire(const std::shared_ptr<WorkerControl>& control,
               const std::atomic<bool>& shutting_down,
               const std::atomic<bool>* abort_flag = nullptr);
  void Release();

 private:
  std::mutex mu_;
  std::condition_variable cv_;
  int max_permits_ = 12;
  int in_use_ = 0;
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_CONNECTION_PERMIT_POOL_H_
