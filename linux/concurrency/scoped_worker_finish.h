#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_SCOPED_WORKER_FINISH_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_SCOPED_WORKER_FINISH_H_

#include <atomic>
#include <memory>

namespace xue_hua_linux_downloader {

/**
 * @brief RAII 工作线程完成标记守卫 / RAII guard marking a worker thread finished on exit.
 */
struct ScopedWorkerFinish {
  std::shared_ptr<std::atomic<bool>> flag;

  ~ScopedWorkerFinish();
};

}  // namespace xue_hua_linux_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_SCOPED_WORKER_FINISH_H_
