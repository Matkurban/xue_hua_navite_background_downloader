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
#include <string>
#include <thread>
#include <vector>

namespace xue_hua_navite_background_downloader {

/**
 * @brief 分片多线程下载配置记录 / Native multipart download configuration record.
 */
struct MultipartConfigRecord {
  /** 是否启用分片下载（默认 true） / Whether multipart download is enabled (default true). */
  bool enabled = true;
  /** 单任务并发分片线程数（1..16，默认 3） / Concurrent chunk threads per task (1..16, default 3). */
  int threads_per_task = 3;
  /** 启用分片的最小文件字节数（默认 2 MiB） / Minimum file size in bytes for multipart (default 2 MiB). */
  int64_t min_file_size_bytes = 2LL * 1024LL * 1024LL;
  /** 单个分片最小字节数（默认 512 KiB） / Minimum chunk size in bytes (default 512 KiB). */
  int64_t min_chunk_size_bytes = 512LL * 1024LL;
  /** 单个分片最大字节数（0 表示自适应均分） / Maximum chunk size in bytes (0 = even split). */
  int64_t max_chunk_size_bytes = 0;
  /** 探测策略（rangeGet / headFirst / headOnly） / Server range probe strategy. */
  std::string probe_strategy = "rangeGet";
  /** 单分片最大独立重试次数（默认 3） / Max retries per chunk (default 3). */
  int chunk_max_retries = 3;
  /** 分片退避重试基准延迟毫秒数（默认 500） / Retry base delay in ms (default 500). */
  int64_t retry_base_delay_ms = 500;
  /** 分片退避重试最大延迟毫秒数（默认 5000） / Retry max delay in ms (default 5000). */
  int64_t retry_max_delay_ms = 5000;
  /** 不支持分片时是否降级单流（默认 true） / Fallback to single-stream when unsupported (default true). */
  bool fallback_to_single_stream = true;
  /** 是否校验 If-Range/ETag 一致性（默认 true） / Validate If-Range/ETag consistency (default true). */
  bool validate_range_consistency = true;
  /** 是否预分配 .part 文件（默认 true） / Preallocate .part file before writing (default true). */
  bool preallocate_file = true;

  /**
   * @brief 从平台通道映射反序列化并钳位分片配置 / Parses and clamps config from platform map.
   * @param map 平台通道参数映射 / Platform channel map pointer.
   * @return 钳位后的分片配置 / Clamped MultipartConfigRecord.
   */
  static MultipartConfigRecord FromMap(const flutter::EncodableMap* map);
};

/**
 * @brief 单个下载分片的状态记录 / State record for an individual download chunk.
 */
struct ChunkRecord {
  /** 0-based 分片序号 / Zero-based chunk index. */
  int index = 0;
  /** 起始字节偏移（含） / Inclusive start byte offset. */
  int64_t start_byte = 0;
  /** 结束字节偏移（含） / Inclusive end byte offset. */
  int64_t end_byte = -1;
  /** 已下载字节数 / Downloaded byte count for this chunk. */
  int64_t downloaded_bytes = 0;
  /** 分片生命周期状态 / Lifecycle status string. */
  std::string status = "pending";
  /** 分片已重试次数 / Number of retries attempted. */
  int retry_count = 0;

  /**
   * @brief 计算该分片总字节数 / Returns total byte length of this chunk.
   * @return 分片总长度 / Total byte length.
   */
  int64_t TotalBytes() const {
    return end_byte >= start_byte ? (end_byte - start_byte + 1) : 0;
  }

  /**
   * @brief 返回该分片是否已完成 / Returns whether this chunk is completed.
   * @return 完成返回 true / True if completed.
   */
  bool IsCompleted() const {
    const int64_t total = TotalBytes();
    return status == "completed" || (total > 0 && downloaded_bytes >= total);
  }

  /**
   * @brief 序列化为平台通道映射 / Serializes this chunk to a platform channel map.
   * @return 通道映射 / EncodableMap representation.
   */
  flutter::EncodableMap ToMap() const;
};

/**
 * @brief `.part.meta` Sidecar 分片元数据持久化结构 / Sidecar metadata stored in `.part.meta`.
 */
struct SidecarMetadata {
  /** 元数据版本号 / Metadata format version. */
  int version = 1;
  /** 关联下载 URL / Associated download URL. */
  std::string url;
  /** 文件总字节数 / Total file size in bytes. */
  int64_t total_bytes = -1;
  /** 服务端 ETag 验证器 / Server ETag validator. */
  std::string etag;
  /** 服务端 Last-Modified 验证器 / Server Last-Modified validator. */
  std::string last_modified;
  /** 分片区间与进度列表 / Ordered list of chunk states. */
  std::vector<ChunkRecord> chunks;

  /**
   * @brief 校验元数据 URL 匹配及分片连续覆盖 `[0, total_bytes - 1]` / Validates URL and contiguous chunk coverage.
   * @param expected_url 期望的下载 URL / Expected download URL.
   * @return 合法返回 true / True if valid.
   */
  bool IsValidFor(const std::string& expected_url) const;
};

/**
 * @brief 单任务系统通知配置记录 / Per-task system notification configuration record.
 */
struct NotificationConfigRecord {
  bool enabled = true;
  std::string title;
  std::string running_body;
  std::string completed_body;
  std::string failed_body;
  bool show_progress = true;

  /** @brief 序列化为平台通道映射 / Serializes to EncodableMap. */
  flutter::EncodableMap ToMap() const;

  /** @brief 从平台通道映射反序列化 / Deserializes from EncodableMap. */
  static NotificationConfigRecord FromMap(const flutter::EncodableMap* map);
};

/**
 * @brief 结构化下载错误记录 / Structured download error record.
 */
struct ErrorRecord {
  bool has_error = false;
  std::string code;
  std::string message;
  int http_status_code = 0;
  bool has_http_status = false;
  bool is_recoverable = true;

  /** @brief 序列化为平台通道映射 / Serializes to EncodableMap. */
  flutter::EncodableMap ToMap() const;
};

/**
 * @brief 完整下载任务的内存与持久化记录 / Full in-memory and persisted record of a download task.
 */
struct TaskRecord {
  std::string task_id;
  std::string url;
  std::string save_directory;
  std::string file_name;
  std::string save_path;
  std::string status = "queued";
  std::string group = "default";
  std::string priority = "normal";
  std::string conflict_resolution = "overwrite";
  std::string method = "GET";
  std::string post_body;
  int64_t downloaded_bytes = 0;
  int64_t total_bytes = -1;
  double progress = 0.0;
  double bytes_per_second = 0.0;
  int64_t estimated_remaining_ms = -1;
  int retry_count = 0;
  int max_retries = 2;
  bool supports_resume = true;
  bool allow_pause = true;
  bool requires_unmetered_network = false;
  std::string expected_checksum;
  std::string checksum_algorithm = "sha256";
  std::string computed_checksum;
  std::string mime_type;
  std::string etag;
  std::string last_modified;
  ErrorRecord error;
  int64_t created_at_ms = 0;
  int64_t updated_at_ms = 0;
  int64_t completed_at_ms = 0;
  std::map<std::string, std::string> headers;
  std::map<std::string, std::string> metadata;
  NotificationConfigRecord notification_config;
  bool has_multipart_override = false;
  MultipartConfigRecord multipart_config;
  bool has_max_bytes_per_second = false;
  int64_t max_bytes_per_second = 0;
  bool has_retry_base_delay_ms = false;
  int64_t retry_base_delay_ms = 500;
  bool has_expected_file_size = false;
  int64_t expected_file_size = -1;
  bool is_multipart = false;
  int chunk_count = 1;
  int active_chunk_count = 0;
  std::vector<ChunkRecord> chunks;

  /** @brief 序列化为平台通道映射（含分片字段） / Serializes to EncodableMap including multipart fields. */
  flutter::EncodableMap ToMap() const;
};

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
   * @brief 管理单任务下全部在途 WinHTTP 请求句柄的控制对象 / Manages multiple active WinHTTP handles per task.
   */
  struct WorkerControl {
    /** 是否已请求停止该任务的工作线程 / Whether worker stop has been requested. */
    std::atomic<bool> stopped{false};
    /** 退出时是否应删除临时文件与分片元数据（取消/移除场景） / Whether worker should delete .part and .part.meta on exit. */
    std::atomic<bool> delete_partial_on_exit{false};
    /** 保护 active_requests 的互斥锁 / Mutex guarding active_requests. */
    std::mutex request_mutex;
    /** 当前活跃的 WinHTTP 请求句柄列表 / Currently active WinHTTP request handles. */
    std::vector<void*> active_requests;

    /**
     * @brief 注册一个在途 HINTERNET 请求句柄 / Registers an active HINTERNET request handle.
     * @param req WinHTTP 请求句柄 / WinHTTP request handle.
     * @return 注册成功返回 true，已停止则返回 false / True if attached, false if stopped.
     */
    bool AttachRequest(void* req);
    /**
     * @brief 注销并关闭指定 HINTERNET 请求句柄 / Detaches and closes a specific HINTERNET request handle.
     * @param req WinHTTP 请求句柄 / WinHTTP request handle.
     */
    void DetachAndCloseRequest(void* req);
    /** @brief 在锁外关闭全部在途请求句柄（不置 stopped） / Closes all active handles outside lock without setting stopped. */
    void DisconnectAllRequests();
    /**
     * @brief 设置停止标志并在锁外关闭全部在途句柄 / Marks stopped and closes all active handles outside lock.
     * @param delete_partial 退出时是否删除临时文件与元数据 / Whether to delete partial files on exit.
     */
    void Cancel(bool delete_partial = false);
  };

  /**
   * @brief 可中断的全局 HTTP 连接许可池 / Interruptible global HTTP connection permit pool.
   */
  class ConnectionPermitPool {
   public:
    explicit ConnectionPermitPool(int initial_max);
    /** @brief 更新全局最大连接上限 / Updates maximum concurrent permits. */
    void UpdateMaxPermits(int new_max);
    /** @brief 申请 1 个连接许可，每 50ms 响应停止标志 / Acquires a permit, polling stop flags every 50ms. */
    bool Acquire(const std::shared_ptr<WorkerControl>& control,
                 const std::atomic<bool>& shutting_down,
                 const std::atomic<bool>* abort_flag = nullptr);
    /** @brief 归还 1 个连接许可 / Releases one permit. */
    void Release();

   private:
    std::mutex mu_;
    std::condition_variable cv_;
    int max_permits_ = 12;
    int in_use_ = 0;
  };

  /**
   * @brief 线程安全的令牌桶带宽限速器 / Thread-safe token-bucket bandwidth limiter.
   */
  class BandwidthLimiter {
   public:
    explicit BandwidthLimiter(int64_t bytes_per_sec);
    /** @brief 更新限速速率（字节/秒，0 为不限速） / Updates rate limit in bytes/sec (0 = unlimited). */
    void UpdateRate(int64_t new_rate);
    /** @brief 消费令牌并在超限时短时间片可中断休眠 / Consumes tokens and sleeps interruptibly when throttled. */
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

  /** @brief 跟踪后台工作线程及其完成标志的结构体 / Tracks a worker thread and its completion flag. */
  struct WorkerThreadEntry {
    /** 工作线程对象 / Worker thread instance. */
    std::thread thread;
    /** 线程退出时置为 true 的原子标志 / Atomic flag set to true when the worker finishes. */
    std::shared_ptr<std::atomic<bool>> finished;
  };

  /** @brief 待在平台线程投递的 Windows 托盘气球通知负载 / Pending Windows tray balloon notification payload. */
  struct PendingNotification {
    /** 通知标题（UTF-16） / Notification title (UTF-16). */
    std::wstring title;
    /** 通知正文（UTF-16） / Notification body (UTF-16). */
    std::wstring body;
    /** 托盘图标提示级别标志 / Balloon info flags (e.g., NIIF_INFO / NIIF_ERROR). */
    DWORD info_flags = 0;
  };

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
  std::string user_agent_ = "XueHuaNativeBackgroundDownloader/1.1.0";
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

  std::map<std::string, TaskRecord> tasks_;
  std::map<std::string, std::shared_ptr<WorkerControl>> active_stop_flags_;
  std::vector<WorkerThreadEntry> worker_threads_;
  std::atomic<bool> shutting_down_{false};
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN_H_
