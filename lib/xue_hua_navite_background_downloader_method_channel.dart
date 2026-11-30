import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

import 'src/models/download_request.dart';
import 'src/models/download_task.dart';
import 'src/models/downloader_capabilities.dart';
import 'src/models/downloader_config.dart';
import 'xue_hua_navite_background_downloader_platform_interface.dart';

/// 基于 [MethodChannel] 与 [EventChannel] 的 [XueHuaNaviteBackgroundDownloaderPlatform] 默认实现。
///
/// An implementation of [XueHuaNaviteBackgroundDownloaderPlatform] that uses
/// a [MethodChannel] for commands and an [EventChannel] for real-time task updates.
class MethodChannelXueHuaNaviteBackgroundDownloader
    extends XueHuaNaviteBackgroundDownloaderPlatform {
  /// 用于调用原生下载器控制指令的方法通道。
  ///
  /// The method channel used to invoke native downloader operations.
  @visibleForTesting
  final MethodChannel methodChannel = const MethodChannel(
    'com.kurban.xue_hua_navite_background_downloader/methods',
  );

  /// 用于接收原生端实时 [DownloadTask] 进度与状态更新的事件通道。
  ///
  /// The event channel used to receive real-time [DownloadTask] updates from native code.
  @visibleForTesting
  final EventChannel eventChannel = const EventChannel(
    'com.kurban.xue_hua_navite_background_downloader/events',
  );

  Stream<DownloadTask>? _taskUpdatesStream;

  /// 订阅原生端推送的任务状态与分片进度实时事件流。
  ///
  /// Broadcast stream of real-time [DownloadTask] state and chunk progress updates from native code.
  ///
  /// 返回 / Returns: 任务更新广播流。/ Broadcast stream of [DownloadTask] snapshots.
  @override
  Stream<DownloadTask> get taskUpdates {
    _taskUpdatesStream ??= eventChannel.receiveBroadcastStream().map((
      dynamic event,
    ) {
      if (event is Map<Object?, Object?>) {
        return DownloadTask.fromMap(event);
      }
      throw FormatException('Unexpected download event payload: $event');
    });
    return _taskUpdatesStream!;
  }

  /// 将全局下载器配置下发至原生引擎。
  ///
  /// Applies global [DownloaderConfig] settings to the native download engine.
  ///
  /// - [config]：全局配置对象（包含并发、分片、限速与磁盘检查参数）。/ Global configuration object.
  @override
  Future<void> configure(DownloaderConfig config) async {
    await methodChannel.invokeMethod<void>('configure', config.toMap());
  }

  /// 查询当前宿主平台的原生引擎与分片/限速能力。
  ///
  /// Queries native platform engine capabilities including multipart and throttling support.
  ///
  /// 返回 / Returns: 平台能力描述对象 [DownloaderCapabilities]。/ Platform capability descriptor.
  @override
  Future<DownloaderCapabilities> getCapabilities() async {
    final map = await methodChannel.invokeMapMethod<Object?, Object?>(
      'getCapabilities',
    );
    if (map == null) {
      throw PlatformException(
        code: 'null_capabilities',
        message: 'Native platform returned null capabilities.',
      );
    }
    return DownloaderCapabilities.fromMap(map);
  }

  /// 向操作系统请求后台下载通知权限。
  ///
  /// Requests system notification permission for download progress and completion alerts.
  ///
  /// 返回 / Returns: 授权成功返回 `true`，否则返回 `false`。/ `true` if granted, `false` otherwise.
  @override
  Future<bool> requestNotificationPermission() async {
    final granted = await methodChannel.invokeMethod<bool>(
      'requestNotificationPermission',
    );
    return granted ?? false;
  }

  /// 将单个下载请求加入原生调度队列。
  ///
  /// Enqueues a single [DownloadRequest] into the native download scheduler.
  ///
  /// - [request]：下载请求参数。/ Download request parameters.
  /// 返回 / Returns: 新建或重置后的 [DownloadTask] 快照。/ Created or reset [DownloadTask] snapshot.
  @override
  Future<DownloadTask> enqueue(DownloadRequest request) async {
    final map = await methodChannel.invokeMapMethod<Object?, Object?>(
      'enqueue',
      request.toMap(),
    );
    if (map == null) {
      throw PlatformException(
        code: 'enqueue_failed',
        message: 'Native platform returned null task on enqueue.',
      );
    }
    return DownloadTask.fromMap(map);
  }

  /// 批量将多个下载请求加入原生调度队列。
  ///
  /// Enqueues a batch of [DownloadRequest] items into the native scheduler.
  ///
  /// - [requests]：下载请求列表。/ List of download requests.
  /// 返回 / Returns: 已创建的 [DownloadTask] 列表。/ List of created [DownloadTask] snapshots.
  @override
  Future<List<DownloadTask>> enqueueAll(List<DownloadRequest> requests) async {
    final list = await methodChannel.invokeListMethod<Object?>(
      'enqueueAll',
      <String, Object?>{'requests': requests.map((r) => r.toMap()).toList()},
    );
    return _parseTaskList(list);
  }

  /// 暂停指定任务并持久化当前断点与分片进度。
  ///
  /// Pauses a running or queued task and persists its checkpoint and chunk progress.
  ///
  /// - [taskId]：目标任务 ID。/ Target task identifier.
  /// 返回 / Returns: 更新后的任务快照；不存在则返回 `null`。/ Updated task snapshot, or `null` if not found.
  @override
  Future<DownloadTask?> pause(String taskId) async {
    final map = await methodChannel.invokeMapMethod<Object?, Object?>(
      'pause',
      <String, Object?>{'taskId': taskId},
    );
    return map != null ? DownloadTask.fromMap(map) : null;
  }

  /// 从断点或分片检查点恢复指定任务。
  ///
  /// Resumes a paused or failed task from its persisted byte offset or chunk checkpoints.
  ///
  /// - [taskId]：目标任务 ID。/ Target task identifier.
  /// 返回 / Returns: 更新后的任务快照；不存在则返回 `null`。/ Updated task snapshot, or `null` if not found.
  @override
  Future<DownloadTask?> resume(String taskId) async {
    final map = await methodChannel.invokeMapMethod<Object?, Object?>(
      'resume',
      <String, Object?>{'taskId': taskId},
    );
    return map != null ? DownloadTask.fromMap(map) : null;
  }

  /// 取消指定任务并按需删除临时 `.part` 与 `.part.meta` 文件。
  ///
  /// Cancels a task and optionally deletes its temporary `.part` and `.part.meta` files.
  ///
  /// - [taskId]：目标任务 ID。/ Target task identifier.
  /// - [deletePartialFile]：是否删除未完成的临时文件，默认 `true`。/ Whether to delete partial files, defaults to `true`.
  /// 返回 / Returns: 更新后的任务快照；不存在则返回 `null`。/ Updated task snapshot, or `null` if not found.
  @override
  Future<DownloadTask?> cancel(
    String taskId, {
    bool deletePartialFile = true,
  }) async {
    final map = await methodChannel.invokeMapMethod<Object?, Object?>(
      'cancel',
      <String, Object?>{
        'taskId': taskId,
        'deletePartialFile': deletePartialFile,
      },
    );
    return map != null ? DownloadTask.fromMap(map) : null;
  }

  /// 重新入队失败或已取消的任务。
  ///
  /// Retries a failed or canceled task by resetting its retry count and re-queuing it.
  ///
  /// - [taskId]：目标任务 ID。/ Target task identifier.
  /// 返回 / Returns: 更新后的任务快照；不存在则返回 `null`。/ Updated task snapshot, or `null` if not found.
  @override
  Future<DownloadTask?> retry(String taskId) async {
    final map = await methodChannel.invokeMapMethod<Object?, Object?>(
      'retry',
      <String, Object?>{'taskId': taskId},
    );
    return map != null ? DownloadTask.fromMap(map) : null;
  }

  /// 从原生持久化存储中移除任务记录并按需删除目标文件。
  ///
  /// Removes a task record from persistent storage and optionally deletes the destination file.
  ///
  /// - [taskId]：目标任务 ID。/ Target task identifier.
  /// - [deleteFile]：是否同时删除已完成的目标文件，默认 `false`。/ Whether to also delete the completed file, defaults to `false`.
  /// 返回 / Returns: 成功移除返回 `true`，否则返回 `false`。/ `true` if removed, `false` otherwise.
  @override
  Future<bool> removeTask(String taskId, {bool deleteFile = false}) async {
    final removed = await methodChannel.invokeMethod<bool>(
      'removeTask',
      <String, Object?>{'taskId': taskId, 'deleteFile': deleteFile},
    );
    return removed ?? false;
  }

  /// 暂停全部或指定分组下所有活跃任务。
  ///
  /// Pauses all active tasks globally or within a specific group.
  ///
  /// - [group]：可选任务分组过滤条件。/ Optional group filter.
  /// 返回 / Returns: 受影响的任务快照列表。/ List of affected [DownloadTask] snapshots.
  @override
  Future<List<DownloadTask>> pauseAll({String? group}) async {
    final list = await methodChannel.invokeListMethod<Object?>(
      'pauseAll',
      <String, Object?>{'group': group},
    );
    return _parseTaskList(list);
  }

  /// 恢复全部或指定分组下所有已暂停任务。
  ///
  /// Resumes all paused tasks globally or within a specific group.
  ///
  /// - [group]：可选任务分组过滤条件。/ Optional group filter.
  /// 返回 / Returns: 受影响的任务快照列表。/ List of affected [DownloadTask] snapshots.
  @override
  Future<List<DownloadTask>> resumeAll({String? group}) async {
    final list = await methodChannel.invokeListMethod<Object?>(
      'resumeAll',
      <String, Object?>{'group': group},
    );
    return _parseTaskList(list);
  }

  /// 取消全部或指定分组下所有未完成任务。
  ///
  /// Cancels all unfinished tasks globally or within a specific group.
  ///
  /// - [group]：可选任务分组过滤条件。/ Optional group filter.
  /// - [deletePartialFiles]：是否删除未完成的临时文件，默认 `true`。/ Whether to delete partial files, defaults to `true`.
  /// 返回 / Returns: 受影响的任务快照列表。/ List of affected [DownloadTask] snapshots.
  @override
  Future<List<DownloadTask>> cancelAll({
    String? group,
    bool deletePartialFiles = true,
  }) async {
    final list = await methodChannel.invokeListMethod<Object?>(
      'cancelAll',
      <String, Object?>{
        'group': group,
        'deletePartialFiles': deletePartialFiles,
      },
    );
    return _parseTaskList(list);
  }

  /// 清理全部或指定分组下已完成的历史任务记录。
  ///
  /// Clears completed task records globally or within a specific group.
  ///
  /// - [group]：可选任务分组过滤条件。/ Optional group filter.
  /// - [deleteFiles]：是否同时删除磁盘上的已完成文件，默认 `false`。/ Whether to delete completed files on disk, defaults to `false`.
  /// 返回 / Returns: 被清理的任务数量。/ Number of cleared task records.
  @override
  Future<int> clearCompleted({String? group, bool deleteFiles = false}) async {
    final count = await methodChannel.invokeMethod<int>(
      'clearCompleted',
      <String, Object?>{'group': group, 'deleteFiles': deleteFiles},
    );
    return count ?? 0;
  }

  /// 按任务 ID 查询单个任务的最新持久化快照。
  ///
  /// Retrieves the latest persisted snapshot for a single task by ID.
  ///
  /// - [taskId]：目标任务 ID。/ Target task identifier.
  /// 返回 / Returns: 任务快照；不存在则返回 `null`。/ Task snapshot, or `null` if not found.
  @override
  Future<DownloadTask?> getTask(String taskId) async {
    final map = await methodChannel.invokeMapMethod<Object?, Object?>(
      'getTask',
      <String, Object?>{'taskId': taskId},
    );
    return map != null ? DownloadTask.fromMap(map) : null;
  }

  /// 查询全部或指定分组下的所有任务快照。
  ///
  /// Retrieves all task snapshots globally or filtered by group.
  ///
  /// - [group]：可选任务分组过滤条件。/ Optional group filter.
  /// 返回 / Returns: 匹配的任务快照列表。/ List of matching [DownloadTask] snapshots.
  @override
  Future<List<DownloadTask>> getAllTasks({String? group}) async {
    final list = await methodChannel.invokeListMethod<Object?>(
      'getAllTasks',
      <String, Object?>{'group': group},
    );
    return _parseTaskList(list);
  }

  /// 将平台通道返回的原始任务列表解析为强类型 [DownloadTask] 列表。
  ///
  /// Parses a raw platform channel list into a typed list of [DownloadTask] instances.
  ///
  /// - [rawList]：原始对象列表，可为空。/ Raw list returned from the method channel, may be null.
  /// 返回 / Returns: 解析后的 [DownloadTask] 列表。/ Parsed list of [DownloadTask] items.
  List<DownloadTask> _parseTaskList(List<Object?>? rawList) {
    if (rawList == null) return const <DownloadTask>[];
    return rawList
        .whereType<Map<Object?, Object?>>()
        .map(DownloadTask.fromMap)
        .toList();
  }
}
