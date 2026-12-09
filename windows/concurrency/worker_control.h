#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_WORKER_CONTROL_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_WORKER_CONTROL_H_

#include <atomic>
#include <mutex>
#include <vector>

namespace xue_hua_navite_background_downloader {

/**
 * @brief 管理单任务下全部在途 WinHTTP 请求句柄的控制对象 / Manages multiple active WinHTTP handles per task.
 */
struct WorkerControl {
  std::atomic<bool> stopped{false};
  std::atomic<bool> delete_partial_on_exit{false};
  std::mutex request_mutex;
  std::vector<void*> active_requests;

  bool AttachRequest(void* req);
  void DetachAndCloseRequest(void* req);
  void DisconnectAllRequests();
  void Cancel(bool delete_partial = false);
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_WORKER_CONTROL_H_
