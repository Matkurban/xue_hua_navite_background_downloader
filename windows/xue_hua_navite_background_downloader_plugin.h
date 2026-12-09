#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN_H_

#include <flutter/event_channel.h>
#include <flutter/event_stream_handler_functions.h>
#include <flutter/method_channel.h>
#include <flutter/plugin_registrar_windows.h>
#include <flutter/standard_method_codec.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "concurrency/bandwidth_limiter.h"
#include "concurrency/connection_permit_pool.h"
#include "concurrency/scoped_worker_finish.h"
#include "concurrency/worker_control.h"
#include "concurrency/worker_thread_entry.h"
#include "models/chunk_record.h"
#include "models/error_record.h"
#include "models/multipart_config_record.h"
#include "models/notification_config_record.h"
#include "models/sidecar_metadata.h"
#include "models/task_record.h"
#include "platform/pending_notification.h"
#include "storage/download_file_helper.h"

namespace xue_hua_navite_background_downloader {

/**
 * @brief Windows 平台原生多任务分片后台下载插件（基于 WinHTTP 与 CNG BCrypt）。
 *
 * Native multi-task parallel multipart background downloader plugin for Windows using WinHTTP and CNG BCrypt.
 */
class XueHuaNaviteBackgroundDownloaderPlugin : public flutter::Plugin {
 public:
  /**
   * @brief 向 Flutter Windows 插件注册器注册通道与插件实例 / Registers plugin and channels with Flutter Windows registrar.
   * @param registrar Flutter Windows 插件注册器 / Plugin registrar pointer.
   */
  static void RegisterWithRegistrar(flutter::PluginRegistrarWindows* registrar);

  /** @brief 构造插件并加载持久化任务 / Constructs plugin and loads persisted tasks. */
  XueHuaNaviteBackgroundDownloaderPlugin();

  /** @brief 析构插件，取消所有在途连接并 join 全部工作线程 / Cancels active handles and joins all worker threads on destruction. */
  virtual ~XueHuaNaviteBackgroundDownloaderPlugin();

  XueHuaNaviteBackgroundDownloaderPlugin(
      const XueHuaNaviteBackgroundDownloaderPlugin&) = delete;
  XueHuaNaviteBackgroundDownloaderPlugin& operator=(
      const XueHuaNaviteBackgroundDownloaderPlugin&) = delete;

  /**
   * @brief 分发处理来自 Flutter 侧的方法通道调用 / Handles incoming Flutter method calls.
   * @param method_call 方法调用描述 / Method call descriptor.
   * @param result 异步结果回调 / Method result callback.
   */
  void HandleMethodCall(
      const flutter::MethodCall<flutter::EncodableValue>& method_call,
      std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result);

 private:
  /**
   * @brief 在持锁状态下创建或重置下载任务并清理旧临时文件 / Creates or resets a download task under state_mutex_.
   * @param args 平台通道传入的请求参数映射 / Request arguments map from platform channel.
   * @param controls_to_cancel 输出参数，收集需在锁外取消的旧工作控制对象 / Output list of stale controls to cancel outside the lock.
   * @return 创建或重置后的任务快照 / Newly created or reset TaskRecord snapshot.
   */
  TaskRecord CreateOrResetTaskLocked(
      const flutter::EncodableMap& args,
      std::vector<std::shared_ptr<WorkerControl>>* controls_to_cancel);
  /**
   * @brief 在持锁状态下暂停指定任务 / Pauses a task under state_mutex_.
   * @param task_id 目标任务唯一标识符 / Target task identifier.
   * @param controls_to_cancel 输出参数，收集需在锁外取消的工作控制对象 / Output list of controls to cancel outside the lock.
   * @return 任务指针，不存在时返回 nullptr / Pointer to the updated TaskRecord, or nullptr if not found.
   */
  TaskRecord* PauseLocked(
      const std::string& task_id,
      std::vector<std::shared_ptr<WorkerControl>>* controls_to_cancel);
  /**
   * @brief 在持锁状态下恢复已暂停或失败的任务 / Resumes a paused or failed task under state_mutex_.
   * @param task_id 目标任务唯一标识符 / Target task identifier.
   * @return 任务指针，不存在时返回 nullptr / Pointer to the updated TaskRecord, or nullptr if not found.
   */
  TaskRecord* ResumeLocked(const std::string& task_id);
  /**
   * @brief 在持锁状态下取消任务并按需删除临时文件 / Cancels a task under state_mutex_.
   * @param task_id 目标任务唯一标识符 / Target task identifier.
   * @param delete_partial 是否删除 `.part` 与 `.part.meta` 临时文件 / Whether to delete `.part` and `.part.meta` files.
   * @param controls_to_cancel 输出参数，收集需在锁外取消的工作控制对象 / Output list of controls to cancel outside the lock.
   * @return 任务指针，不存在时返回 nullptr / Pointer to the updated TaskRecord, or nullptr if not found.
   */
  TaskRecord* CancelLocked(
      const std::string& task_id, bool delete_partial,
      std::vector<std::shared_ptr<WorkerControl>>* controls_to_cancel);
  /**
   * @brief 在持锁状态下重试任务 / Retries a task under state_mutex_.
   * @param task_id 目标任务唯一标识符 / Target task identifier.
   * @param controls_to_cancel 输出参数，收集需在锁外取消的旧工作控制对象 / Output list of controls to cancel outside the lock.
   * @return 任务指针，不存在时返回 nullptr / Pointer to the updated TaskRecord, or nullptr if not found.
   */
  TaskRecord* RetryLocked(
      const std::string& task_id,
      std::vector<std::shared_ptr<WorkerControl>>* controls_to_cancel);
  /**
   * @brief 在持锁状态下移除任务记录并按需删除文件 / Removes a task record under state_mutex_.
   * @param task_id 目标任务唯一标识符 / Target task identifier.
   * @param delete_file 是否同时删除最终目标文件 / Whether to also delete the final downloaded file.
   * @param controls_to_cancel 输出参数，收集需在锁外取消的旧工作控制对象 / Output list of controls to cancel outside the lock.
   * @return 移除成功返回 true，任务不存在返回 false / True if removed, false if not found.
   */
  bool RemoveTaskLocked(
      const std::string& task_id, bool delete_file,
      std::vector<std::shared_ptr<WorkerControl>>* controls_to_cancel);

  /**
   * @brief 从磁盘同步 .part 与 .part.meta 进度至任务记录 / Syncs downloaded bytes and chunks from disk.
   * @param rec 待同步的任务记录指针 / Pointer to the TaskRecord to synchronize.
   */
  void SyncDownloadedBytesFromDiskLocked(TaskRecord* rec);
  /** @brief 按优先级调度排队中的任务直至并发上限 / Schedules queued tasks by priority up to concurrency limit. */
  void ScheduleQueueLocked();
  /** @brief 回收并 join 已退出的后台工作线程 / Joins and reaps finished worker threads. */
  void ReapFinishedWorkersLocked();
  /**
   * @brief 从活跃控制表中安全移除指定工作控制对象 / Removes active WorkerControl if it matches.
   * @param task_id 目标任务唯一标识符 / Target task identifier.
   * @param control 当前工作线程持有的控制对象 / WorkerControl owned by the exiting worker.
   */
  void EraseActiveControlLocked(const std::string& task_id,
                                const std::shared_ptr<WorkerControl>& control);
  /**
   * @brief 执行单任务的探测、分片/单流下载、重试、校验与原子落盘 / Executes probe, multipart/single download, retries, checksum, and commit.
   * @param task_id 目标任务唯一标识符 / Target task identifier.
   * @param control 任务停止与句柄控制对象 / Stop and handle control object for this task.
   * @param finished_flag 线程退出时置为 true 的完成标志 / Atomic completion flag set to true upon thread exit.
   */
  void RunDownloadWorker(std::string task_id,
                         std::shared_ptr<WorkerControl> control,
                         std::shared_ptr<std::atomic<bool>> finished_flag);
  /**
   * @brief 将任务快照投递到平台线程事件通道 / Dispatches task snapshot to Flutter EventChannel on platform thread.
   * @param record 待推送的任务快照 / TaskRecord snapshot to emit.
   */
  void EmitTaskUpdate(const TaskRecord& record);
  /** @brief 创建用于跨线程事件派发的隐藏消息窗口 / Creates hidden message-only window for platform-thread dispatch. */
  void StartEventDispatcher();
  /** @brief 停止并销毁隐藏消息窗口与托盘图标 / Stops and destroys message window and tray icon. */
  void StopEventDispatcher();
  /** @brief 在平台线程刷新所有待发任务事件 / Flushes queued task updates on platform thread. */
  void FlushTaskUpdates();
  /** @brief 在平台线程刷新所有待发系统通知 / Flushes queued tray notifications on platform thread. */
  void FlushNotifications();
  /**
   * @brief 清理托盘通知图标并取消定时器 / Removes tray icon and kills cleanup timer.
   * @param hwnd 关联的隐藏消息窗口句柄 / Associated hidden message-only window handle.
   */
  void CleanupTrayIcon(HWND hwnd);
  /**
   * @brief 隐藏消息窗口过程函数 / Window procedure for hidden event-dispatch window.
   * @param hwnd 窗口句柄 / Window handle.
   * @param message Windows 消息标识 / Windows message identifier.
   * @param wparam 消息附加参数 WPARAM / Additional message parameter WPARAM.
   * @param lparam 消息附加参数 LPARAM / Additional message parameter LPARAM.
   * @return 消息处理结果 / Message processing result.
   */
  static LRESULT CALLBACK EventDispatcherWndProc(HWND hwnd,
                                                 UINT message,
                                                 WPARAM wparam,
                                                 LPARAM lparam);
  /**
   * @brief 构造并投递完成/失败系统通知 / Enqueues completion or failure tray notification.
   * @param record 触发通知的任务快照 / TaskRecord snapshot triggering the notification.
   * @param notifications_enabled 全局通知开关状态 / Global notifications master switch.
   */
  void ShowSystemNotification(const TaskRecord& record,
                              bool notifications_enabled);

  /** @brief 原子持久化全部任务至 TSV 文件 / Atomically persists tasks to TSV file. */
  void PersistTasksLocked();
  /** @brief 启动时从 TSV 文件恢复任务列表 / Loads persisted tasks from TSV file on startup. */
  void LoadPersistedTasksLocked();
  /**
   * @brief 返回持久化 TSV 文件完整路径 / Returns full path to the persistence TSV file.
   * @return TSV 持久化文件绝对路径 / Absolute path to the persistence TSV file.
   */
  std::string GetPersistenceFilePath() const;
  /**
   * @brief 返回 Windows 默认下载目录并确保存在 / Returns and ensures default Windows download directory.
   * @return 默认下载目录绝对路径 / Absolute path to the default download directory.
   */
  std::string GetDefaultDownloadDirectory() const;

  mutable std::mutex state_mutex_;
  std::mutex sink_mutex_;
  std::unique_ptr<flutter::EventSink<flutter::EncodableValue>> event_sink_;

  HWND event_hwnd_ = nullptr;
  std::mutex event_queue_mutex_;
  std::vector<flutter::EncodableValue> pending_events_;
  std::vector<PendingNotification> pending_notifications_;
  bool event_dispatch_posted_ = false;
  bool notification_dispatch_posted_ = false;
  bool dispatcher_alive_ = false;
  bool tray_icon_added_ = false;

  int max_concurrent_tasks_ = 3;
  int connect_timeout_ms_ = 15000;
  int read_timeout_ms_ = 30000;
  int64_t progress_update_interval_ms_ = 250;
  bool enable_notifications_ = true;
  std::string user_agent_ = "XueHuaNativeBackgroundDownloader/1.2.0";
  std::map<std::string, std::string> default_headers_;
  bool auto_resume_on_startup_ = false;
  MultipartConfigRecord multipart_config_;
  int max_total_connections_ = 12;
  int64_t max_bytes_per_second_ = 0;
  int buffer_size_bytes_ = 64 * 1024;
  bool check_disk_space_ = true;
  int max_redirects_ = 10;

  ConnectionPermitPool connection_pool_{12};
  BandwidthLimiter global_bandwidth_limiter_{0};

  std::set<std::string> ReservedTaskPathsLocked(
      const std::string& exclude_task_id) const;

  std::map<std::string, TaskRecord> tasks_;
  std::set<std::string> startup_interrupted_task_ids_;
  std::map<std::string, std::shared_ptr<WorkerControl>> active_stop_flags_;
  std::vector<WorkerThreadEntry> worker_threads_;
  std::atomic<bool> shutting_down_{false};
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN_H_
