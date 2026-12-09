library;

export 'src/models/download_chunk.dart';
export 'src/models/download_error.dart';
export 'src/models/download_notification_config.dart';
export 'src/models/download_request.dart';
export 'src/models/download_task.dart';
export 'src/models/downloader_capabilities.dart';
export 'src/models/downloader_config.dart';
export 'src/models/enums/checksum_algorithm.dart';
export 'src/models/enums/download_chunk_status.dart';
export 'src/models/enums/download_conflict_resolution.dart';
export 'src/models/enums/download_http_method.dart';
export 'src/models/enums/download_priority.dart';
export 'src/models/enums/download_status.dart';
export 'src/models/enums/multipart_probe_strategy.dart';
export 'src/models/multipart_download_config.dart';
export 'xue_hua_navite_background_downloader_method_channel.dart';
export 'xue_hua_navite_background_downloader_platform_interface.dart';

import 'src/models/download_request.dart';
import 'src/models/download_task.dart';
import 'src/models/downloader_capabilities.dart';
import 'src/models/downloader_config.dart';
import 'xue_hua_navite_background_downloader_platform_interface.dart';

/// 支持 Android、iOS、macOS、Windows、Linux 五端的原生多任务分片后台下载器入口类。
///
/// Native multi-task parallel multipart background downloader for Android, iOS, macOS, Windows, and Linux.
///
/// 推荐通过 [XueHuaNaviteBackgroundDownloader.instance] 单例进行全局配置、单任务/批量入队、
/// 暂停/恢复/取消/重试、跨重启任务查询以及通过 [taskUpdates] 监听实时进度事件。
///
/// Use [XueHuaNaviteBackgroundDownloader.instance] to configure global concurrency and multipart
/// settings, enqueue single or batch downloads, pause/resume/cancel/retry tasks, query persisted
/// tasks across app restarts, and listen to real-time progress events via [taskUpdates].
class XueHuaNaviteBackgroundDownloader {
  /// 构造 [XueHuaNaviteBackgroundDownloader] 实例。
  ///
  /// 建议优先使用共享单例 [XueHuaNaviteBackgroundDownloader.instance]。
  ///
  /// Constructs a [XueHuaNaviteBackgroundDownloader] instance.
  /// Prefer using [XueHuaNaviteBackgroundDownloader.instance] for singleton access.
  XueHuaNaviteBackgroundDownloader();

  /// [XueHuaNaviteBackgroundDownloader] 的共享全局单例。
  ///
  /// Shared singleton instance of [XueHuaNaviteBackgroundDownloader].
  static final XueHuaNaviteBackgroundDownloader instance =
      XueHuaNaviteBackgroundDownloader();

  /// 当前激活的平台实现实例。
  ///
  /// Active platform implementation instance.
  XueHuaNaviteBackgroundDownloaderPlatform get _platform =>
      XueHuaNaviteBackgroundDownloaderPlatform.instance;

  /// 广播流：每当原生端任务状态、总进度或分片进度变化时发射最新 [DownloadTask] 快照。
  ///
  /// Broadcast stream emitting [DownloadTask] snapshots whenever a task's status
  /// or download progress changes on the native platform.
  Stream<DownloadTask> get taskUpdates => _platform.taskUpdates;

  /// 返回仅包含指定 [taskId] 更新事件的过滤流。
  ///
  /// Returns a filtered stream of updates for a specific [taskId].
  ///
  /// - [taskId]：要监听的目标任务 ID。/ Target task identifier to watch.
  /// 返回 / Returns: 过滤后的 [DownloadTask] 事件流。/ Filtered [DownloadTask] stream.
  Stream<DownloadTask> watchTask(String taskId) =>
      taskUpdates.where((task) => task.taskId == taskId);

  /// 返回仅包含指定任务分组 [group] 更新事件的过滤流。
  ///
  /// Returns a filtered stream of updates for a specific task [group].
  ///
  /// - [group]：要监听的任务分组名。/ Target task group name to watch.
  /// 返回 / Returns: 过滤后的 [DownloadTask] 事件流。/ Filtered [DownloadTask] stream.
  Stream<DownloadTask> watchGroup(String group) =>
      taskUpdates.where((task) => task.group == group);

  /// 配置全局下载器参数，包括并发任务数、分片多线程策略、连接池上限、限速与通知渠道等。
  ///
  /// Configures global downloader parameters such as [DownloaderConfig.maxConcurrentTasks],
  /// [DownloaderConfig.multipartConfig], connection pool limits, bandwidth throttling,
  /// timeouts, notification channel settings, and startup recovery behavior.
  ///
  /// - [config]：全局下载器配置。/ Global downloader configuration.
  /// 返回 / Returns: 原生配置应用完成后结束的 `Future`。/ A `Future` that completes when configured.
  Future<void> configure(DownloaderConfig config) {
    return _platform.configure(config);
  }

  /// 查询当前平台的原生下载能力、默认下载目录与 [DownloaderCapabilities.taskStorePath]。
  ///
  /// Queries the current platform's native download capabilities, default directory,
  /// and [DownloaderCapabilities.taskStorePath].
  ///
  /// 返回 / Returns: 当前平台的 [DownloaderCapabilities]。/ Native capabilities for the host platform.
  Future<DownloaderCapabilities> getCapabilities() {
    return _platform.getCapabilities();
  }

  /// 在需要运行时授权的平台（Android 13+、iOS、macOS）请求系统通知权限。
  ///
  /// Requests system notification permissions on platforms that require runtime user consent
  /// (Android 13+, iOS, and macOS).
  ///
  /// 返回 / Returns: 若已获得通知授权则返回 `true`。/ `true` if notifications are authorized.
  Future<bool> requestNotificationPermission() {
    return _platform.requestNotificationPermission();
  }

  /// 将单个 [DownloadRequest] 入队至原生优先级调度队列。
  ///
  /// Enqueues a single [DownloadRequest] into the native priority queue.
  ///
  /// - [request]：待下载任务请求，其 [DownloadRequest.url] 不可为空。/ Download request with a non-empty [DownloadRequest.url].
  /// 返回 / Returns: 初始 [DownloadTask] 快照。/ Initial [DownloadTask] snapshot.
  Future<DownloadTask> enqueue(DownloadRequest request) {
    if (request.url.trim().isEmpty) {
      throw ArgumentError.value(
        request.url,
        'request.url',
        'Download URL must not be empty.',
      );
    }
    return _platform.enqueue(request);
  }

  /// 批量将多个 [DownloadRequest] 一次性提交至原生下载队列。
  ///
  /// Enqueues multiple [DownloadRequest] items in a single batch call.
  ///
  /// - [requests]：待入队的下载请求列表。/ List of download requests to enqueue.
  /// 返回 / Returns: 创建后的初始 [DownloadTask] 快照列表。/ List of initial [DownloadTask] snapshots.
  Future<List<DownloadTask>> enqueueAll(List<DownloadRequest> requests) {
    if (requests.isEmpty) {
      return Future<List<DownloadTask>>.value(const <DownloadTask>[]);
    }
    for (final request in requests) {
      if (request.url.trim().isEmpty) {
        throw ArgumentError.value(
          request.url,
          'requests.url',
          'Download URL must not be empty.',
        );
      }
    }
    return _platform.enqueueAll(requests);
  }

  /// 暂停指定 [taskId] 的运行中或排队中下载任务，保留磁盘断点与分片元数据。
  ///
  /// Pauses a running or queued download task by [taskId], keeping partial data on disk.
  ///
  /// - [taskId]：目标任务 ID。/ Target task identifier.
  /// 返回 / Returns: 更新后的 [DownloadTask] 快照，未找到时返回 `null`。/ Updated [DownloadTask], or `null` if not found.
  Future<DownloadTask?> pause(String taskId) {
    return _platform.pause(taskId);
  }

  /// 恢复指定 [taskId] 的已暂停任务，通过 HTTP `Range` 或分片断点继续下载。
  ///
  /// Resumes a paused download task by [taskId] using HTTP `Range` or persisted chunk checkpoints.
  ///
  /// - [taskId]：目标任务 ID。/ Target task identifier.
  /// 返回 / Returns: 更新后的 [DownloadTask] 快照，未找到时返回 `null`。/ Updated [DownloadTask], or `null` if not found.
  Future<DownloadTask?> resume(String taskId) {
    return _platform.resume(taskId);
  }

  /// 取消指定 [taskId] 的下载任务，并可选择删除临时 `.part` 及 `.part.meta` 文件。
  ///
  /// Cancels a download task by [taskId] and optionally deletes its temporary `.part` and `.part.meta` files.
  ///
  /// - [taskId]：目标任务 ID。/ Target task identifier.
  /// - [deletePartialFile]：是否删除临时断点文件，默认 `true`。/ Whether to delete temporary partial files (defaults to `true`).
  /// 返回 / Returns: 更新后的 [DownloadTask] 快照，未找到时返回 `null`。/ Updated [DownloadTask], or `null` if not found.
  Future<DownloadTask?> cancel(String taskId, {bool deletePartialFile = true}) {
    return _platform.cancel(taskId, deletePartialFile: deletePartialFile);
  }

  /// 重试指定 [taskId] 的失败或已取消下载任务。
  ///
  /// Retries a failed or canceled download task by [taskId].
  ///
  /// - [taskId]：目标任务 ID。/ Target task identifier.
  /// 返回 / Returns: 更新后的 [DownloadTask] 快照，未找到时返回 `null`。/ Updated [DownloadTask], or `null` if not found.
  Future<DownloadTask?> retry(String taskId) {
    return _platform.retry(taskId);
  }

  /// 从持久化任务存储中移除指定 [taskId] 的记录（若处于活跃状态则先取消）。
  ///
  /// Removes a task from the persistent task store (canceling it first if active)
  /// and optionally deletes the downloaded destination file when [deleteFile] is `true`.
  ///
  /// - [taskId]：目标任务 ID。/ Target task identifier.
  /// - [deleteFile]：是否同时删除已下载的目标文件，默认 `false`。/ Whether to also delete the downloaded file (defaults to `false`).
  /// 返回 / Returns: 成功移除时返回 `true`。/ `true` if removed.
  Future<bool> removeTask(String taskId, {bool deleteFile = false}) {
    return _platform.removeTask(taskId, deleteFile: deleteFile);
  }

  /// 暂停所有运行中与排队中的任务，可选按 [group] 限定范围。
  ///
  /// Pauses all running and queued tasks, optionally scoped to [group].
  ///
  /// - [group]：可选分组过滤条件。/ Optional group filter.
  /// 返回 / Returns: 受影响任务的最新快照列表。/ Updated [DownloadTask] snapshots.
  Future<List<DownloadTask>> pauseAll({String? group}) {
    return _platform.pauseAll(group: group);
  }

  /// 恢复所有已暂停的任务，可选按 [group] 限定范围。
  ///
  /// Resumes all paused tasks, optionally scoped to [group].
  ///
  /// - [group]：可选分组过滤条件。/ Optional group filter.
  /// 返回 / Returns: 受影响任务的最新快照列表。/ Updated [DownloadTask] snapshots.
  Future<List<DownloadTask>> resumeAll({String? group}) {
    return _platform.resumeAll(group: group);
  }

  /// 取消所有活跃与已暂停的任务，可选按 [group] 限定范围。
  ///
  /// Cancels all active and paused tasks, optionally scoped to [group].
  ///
  /// - [group]：可选分组过滤条件。/ Optional group filter.
  /// - [deletePartialFiles]：是否删除临时断点与分片元数据文件，默认 `true`。/ Whether to delete temporary partial files (defaults to `true`).
  /// 返回 / Returns: 受影响任务的最新快照列表。/ Updated [DownloadTask] snapshots.
  Future<List<DownloadTask>> cancelAll({
    String? group,
    bool deletePartialFiles = true,
  }) {
    return _platform.cancelAll(
      group: group,
      deletePartialFiles: deletePartialFiles,
    );
  }

  /// 从持久化存储中清除所有已完成任务，可选删除磁盘文件。
  ///
  /// Clears all completed tasks from the persistent store, optionally deleting their files.
  ///
  /// - [group]：可选分组过滤条件。/ Optional group filter.
  /// - [deleteFiles]：是否同时删除已下载文件，默认 `false`。/ Whether to delete completed files on disk (defaults to `false`).
  /// 返回 / Returns: 清除的任务数量。/ Number of cleared tasks.
  Future<int> clearCompleted({String? group, bool deleteFiles = false}) {
    return _platform.clearCompleted(group: group, deleteFiles: deleteFiles);
  }

  /// 按 [taskId] 查询任务的最新快照。
  ///
  /// Returns the latest snapshot of a task by [taskId], or `null` if not found.
  ///
  /// - [taskId]：目标任务 ID。/ Target task identifier.
  /// 返回 / Returns: 匹配的 [DownloadTask] 或 `null`。/ Matching [DownloadTask], or `null`.
  Future<DownloadTask?> getTask(String taskId) {
    return _platform.getTask(taskId);
  }

  /// 查询所有持久化与活跃中的下载任务，可选按 [group] 过滤。
  ///
  /// Returns all persisted and active download tasks, optionally filtered by [group].
  ///
  /// - [group]：可选分组过滤条件。/ Optional group filter.
  /// 返回 / Returns: [DownloadTask] 快照列表。/ List of [DownloadTask] snapshots.
  Future<List<DownloadTask>> getAllTasks({String? group}) {
    return _platform.getAllTasks(group: group);
  }
}
