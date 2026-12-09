#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_WORKER_STOP_CONTROL_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_WORKER_STOP_CONTROL_H_

#include <atomic>

namespace xue_hua_linux_downloader {

/**
 * @brief 单任务停止与临时文件清理控制结构 / Per-task stop and partial-file cleanup control flags.
 */
struct WorkerStopControl {
  std::atomic<bool> stopped{false};
  std::atomic<bool> delete_partial_on_exit{false};
};

}  // namespace xue_hua_linux_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_CONCURRENCY_WORKER_STOP_CONTROL_H_
