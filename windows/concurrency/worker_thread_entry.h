#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_WORKER_THREAD_ENTRY_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_WORKER_THREAD_ENTRY_H_

#include <atomic>
#include <memory>
#include <thread>

namespace xue_hua_navite_background_downloader {

/**
 * @brief 跟踪后台工作线程及其完成标志的结构体 / Tracks a worker thread and its completion flag.
 */
struct WorkerThreadEntry {
  std::thread thread;
  std::shared_ptr<std::atomic<bool>> finished;
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_WORKER_THREAD_ENTRY_H_
