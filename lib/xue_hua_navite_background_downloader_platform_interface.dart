import 'package:plugin_platform_interface/plugin_platform_interface.dart';

import 'src/models/download_request.dart';
import 'src/models/download_task.dart';
import 'src/models/downloader_capabilities.dart';
import 'src/models/downloader_config.dart';
import 'xue_hua_navite_background_downloader_method_channel.dart';

/// `xue_hua_navite_background_downloader` 平台实现必须继承的抽象接口。
///
/// The interface that platform-specific implementations of
/// `xue_hua_navite_background_downloader` must extend.
abstract class XueHuaNaviteBackgroundDownloaderPlatform
    extends PlatformInterface {
  /// 构造 [XueHuaNaviteBackgroundDownloaderPlatform] 实例。
  ///
  /// Constructs a [XueHuaNaviteBackgroundDownloaderPlatform].
  XueHuaNaviteBackgroundDownloaderPlatform() : super(token: _token);

  static final Object _token = Object();

  static XueHuaNaviteBackgroundDownloaderPlatform _instance =
      MethodChannelXueHuaNaviteBackgroundDownloader();

  /// 当前激活的 [XueHuaNaviteBackgroundDownloaderPlatform] 默认实现实例。
  ///
  /// 默认为 [MethodChannelXueHuaNaviteBackgroundDownloader]。
  ///
  /// The default instance of [XueHuaNaviteBackgroundDownloaderPlatform] to use.
  /// Defaults to [MethodChannelXueHuaNaviteBackgroundDownloader].
  static XueHuaNaviteBackgroundDownloaderPlatform get instance => _instance;

  /// 设置当前平台实现实例（仅供平台注册或测试替换使用）。
  ///
  /// Sets the active platform-specific implementation instance.
  ///
  /// - [instance]：继承自 [XueHuaNaviteBackgroundDownloaderPlatform] 的实现对象。/ Implementation extending [XueHuaNaviteBackgroundDownloaderPlatform].
  static set instance(XueHuaNaviteBackgroundDownloaderPlatform instance) {
    PlatformInterface.verifyToken(instance, _token);
    _instance = instance;
  }

  /// 实时推送 [DownloadTask] 状态与进度变更的广播流。
  ///
  /// Broadcast stream of real-time [DownloadTask] state and progress updates.
  Stream<DownloadTask> get taskUpdates {
    throw UnimplementedError('taskUpdates has not been implemented.');
  }

  /// 将全局 [DownloaderConfig] 配置应用到原生下载管理器。
  ///
  /// Applies global [DownloaderConfig] settings to the native download manager.
  ///
  /// - [config]：全局下载器配置。/ Global downloader configuration.
  /// 返回 / Returns: 配置生效后完成的 `Future`。/ A `Future` that completes when applied.
  Future<void> configure(DownloaderConfig config) {
    throw UnimplementedError('configure() has not been implemented.');
  }

  /// 查询当前宿主平台原生下载引擎的能力与默认目录信息。
  ///
  /// Queries the active platform's native downloader capabilities and default directory.
  ///
  /// 返回 / Returns: 原生能力快照 [DownloaderCapabilities]。/ A [DownloaderCapabilities] snapshot.
  Future<DownloaderCapabilities> getCapabilities() {
    throw UnimplementedError('getCapabilities() has not been implemented.');
  }

  /// 请求系统通知权限（Android 13+、iOS、macOS 等需用户授权的平台）。
  ///
  /// Requests system notification permission if required by the host OS (Android 13+, iOS, macOS).
  ///
  /// 返回 / Returns: 若已获得通知授权则返回 `true`。/ `true` if notifications are authorized.
  Future<bool> requestNotificationPermission() {
    throw UnimplementedError(
      'requestNotificationPermission() has not been implemented.',
    );
  }

  /// 将单个 [DownloadRequest] 入队并返回初始 [DownloadTask] 快照。
  ///
  /// Enqueues a single [DownloadRequest] and returns its initial [DownloadTask] snapshot.
  ///
  /// - [request]：下载请求描述对象。/ The download request to schedule.
  /// 返回 / Returns: 创建后的初始 [DownloadTask] 快照。/ The initial [DownloadTask] snapshot.
  Future<DownloadTask> enqueue(DownloadRequest request) {
    throw UnimplementedError('enqueue() has not been implemented.');
  }

  /// 批量将多个 [DownloadRequest] 入队并返回对应的初始 [DownloadTask] 列表。
  ///
  /// Enqueues multiple [DownloadRequest] items in a single batch and returns their initial [DownloadTask] snapshots.
  ///
  /// - [requests]：待入队的下载请求列表。/ List of download requests to enqueue.
  /// 返回 / Returns: 初始 [DownloadTask] 快照列表。/ List of initial [DownloadTask] snapshots.
  Future<List<DownloadTask>> enqueueAll(List<DownloadRequest> requests) {
    throw UnimplementedError('enqueueAll() has not been implemented.');
  }

  /// 暂停指定 [taskId] 的运行中或排队中任务，并在磁盘保留已下载数据。
  ///
  /// Pauses an active or queued download task by [taskId], preserving partial bytes on disk.
  ///
  /// - [taskId]：目标任务唯一 ID。/ Unique identifier of the task to pause.
  /// 返回 / Returns: 更新后的 [DownloadTask] 快照，未找到时返回 `null`。/ Updated [DownloadTask], or `null` if not found.
  Future<DownloadTask?> pause(String taskId) {
    throw UnimplementedError('pause() has not been implemented.');
  }

  /// 恢复指定 [taskId] 的已暂停任务并从已保存断点或分片进度继续下载。
  ///
  /// Resumes a paused download task by [taskId] from its saved byte offset or chunk checkpoints.
  ///
  /// - [taskId]：目标任务唯一 ID。/ Unique identifier of the task to resume.
  /// 返回 / Returns: 更新后的 [DownloadTask] 快照，未找到时返回 `null`。/ Updated [DownloadTask], or `null` if not found.
  Future<DownloadTask?> resume(String taskId) {
    throw UnimplementedError('resume() has not been implemented.');
  }

  /// 取消指定 [taskId] 的下载任务，并按需删除临时 `.part` 与分片元数据文件。
  ///
  /// Cancels a download task by [taskId] and optionally removes its partial `.part` and chunk metadata files.
  ///
  /// - [taskId]：目标任务唯一 ID。/ Unique identifier of the task to cancel.
  /// - [deletePartialFile]：是否同时删除临时分片与断点文件，默认 `true`。/ Whether to delete temporary partial files (defaults to `true`).
  /// 返回 / Returns: 更新后的 [DownloadTask] 快照，未找到时返回 `null`。/ Updated [DownloadTask], or `null` if not found.
  Future<DownloadTask?> cancel(String taskId, {bool deletePartialFile = true}) {
    throw UnimplementedError('cancel() has not been implemented.');
  }

  /// 重试指定 [taskId] 的失败或已取消任务。
  ///
  /// Retries a failed or canceled download task by [taskId].
  ///
  /// - [taskId]：目标任务唯一 ID。/ Unique identifier of the task to retry.
  /// 返回 / Returns: 更新后的 [DownloadTask] 快照，未找到时返回 `null`。/ Updated [DownloadTask], or `null` if not found.
  Future<DownloadTask?> retry(String taskId) {
    throw UnimplementedError('retry() has not been implemented.');
  }

  /// 从持久化存储中移除指定 [taskId] 的任务记录（若处于活跃状态则先取消）。
  ///
  /// Removes a task record from the persisted queue (canceling it first if active).
  ///
  /// - [taskId]：目标任务唯一 ID。/ Unique identifier of the task to remove.
  /// - [deleteFile]：是否同时删除已下载的目标文件，默认 `false`。/ Whether to also delete the downloaded file (defaults to `false`).
  /// 返回 / Returns: 若任务存在并已成功移除则返回 `true`。/ `true` if the task existed and was removed.
  Future<bool> removeTask(String taskId, {bool deleteFile = false}) {
    throw UnimplementedError('removeTask() has not been implemented.');
  }

  /// 暂停所有排队中或运行中的任务，可选按 [group] 过滤。
  ///
  /// Pauses all currently queued or running tasks, optionally filtered by [group].
  ///
  /// - [group]：可选分组过滤条件。/ Optional group filter.
  /// 返回 / Returns: 受影响任务的最新快照列表。/ List of updated [DownloadTask] snapshots.
  Future<List<DownloadTask>> pauseAll({String? group}) {
    throw UnimplementedError('pauseAll() has not been implemented.');
  }

  /// 恢复所有已暂停的任务，可选按 [group] 过滤。
  ///
  /// Resumes all currently paused tasks, optionally filtered by [group].
  ///
  /// - [group]：可选分组过滤条件。/ Optional group filter.
  /// 返回 / Returns: 受影响任务的最新快照列表。/ List of updated [DownloadTask] snapshots.
  Future<List<DownloadTask>> resumeAll({String? group}) {
    throw UnimplementedError('resumeAll() has not been implemented.');
  }

  /// 取消所有活跃与已暂停的任务，可选按 [group] 过滤。
  ///
  /// Cancels all active and paused tasks, optionally filtered by [group].
  ///
  /// - [group]：可选分组过滤条件。/ Optional group filter.
  /// - [deletePartialFiles]：是否同时删除临时断点与分片文件，默认 `true`。/ Whether to delete temporary partial files (defaults to `true`).
  /// 返回 / Returns: 受影响任务的最新快照列表。/ List of updated [DownloadTask] snapshots.
  Future<List<DownloadTask>> cancelAll({
    String? group,
    bool deletePartialFiles = true,
  }) {
    throw UnimplementedError('cancelAll() has not been implemented.');
  }

  /// 清理持久化存储中所有已完成的任务记录，可选按 [group] 过滤。
  ///
  /// Removes all completed tasks from the persisted task store, optionally filtered by [group].
  ///
  /// - [group]：可选分组过滤条件。/ Optional group filter.
  /// - [deleteFiles]：是否同时删除已完成的目标文件，默认 `false`。/ Whether to also delete completed files on disk (defaults to `false`).
  /// 返回 / Returns: 被清理的任务数量。/ Number of cleared tasks.
  Future<int> clearCompleted({String? group, bool deleteFiles = false}) {
    throw UnimplementedError('clearCompleted() has not been implemented.');
  }

  /// 获取指定 [taskId] 的最新任务快照。
  ///
  /// Retrieves the current snapshot of a specific task by [taskId].
  ///
  /// - [taskId]：目标任务唯一 ID。/ Unique identifier of the task.
  /// 返回 / Returns: 匹配的 [DownloadTask] 快照，不存在时返回 `null`。/ Matching [DownloadTask], or `null` if not found.
  Future<DownloadTask?> getTask(String taskId) {
    throw UnimplementedError('getTask() has not been implemented.');
  }

  /// 获取所有持久化与活跃中的下载任务，可选按 [group] 过滤。
  ///
  /// Retrieves all persisted and active download tasks, optionally filtered by [group].
  ///
  /// - [group]：可选分组过滤条件。/ Optional group filter.
  /// 返回 / Returns: 任务快照列表。/ List of [DownloadTask] snapshots.
  Future<List<DownloadTask>> getAllTasks({String? group}) {
    throw UnimplementedError('getAllTasks() has not been implemented.');
  }
}
