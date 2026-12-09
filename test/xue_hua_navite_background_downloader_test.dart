import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:xue_hua_navite_background_downloader/xue_hua_navite_background_downloader.dart';

class FakeXueHuaBackgroundDownloaderPlatform
    with MockPlatformInterfaceMixin
    implements XueHuaNaviteBackgroundDownloaderPlatform {
  final StreamController<DownloadTask> controller =
      StreamController<DownloadTask>.broadcast();
  final Map<String, DownloadTask> store = <String, DownloadTask>{};
  DownloaderConfig? lastConfig;

  @override
  Stream<DownloadTask> get taskUpdates => controller.stream;

  @override
  Future<void> configure(DownloaderConfig config) async {
    lastConfig = config;
  }

  @override
  Future<DownloaderCapabilities> getCapabilities() async {
    return const DownloaderCapabilities(
      platform: 'macos',
      nativeEngine: 'URLSession',
      supportsBackgroundExecution: true,
      supportsPauseResume: true,
      supportsSystemNotifications: true,
      supportsPersistence: true,
      supportsChecksumVerification: true,
      supportsNetworkConstraints: true,
      defaultDownloadDirectory: '/tmp/downloads',
    );
  }

  @override
  Future<bool> requestNotificationPermission() async => true;

  @override
  Future<DownloadTask> enqueue(DownloadRequest request) async {
    final id = request.taskId ?? 'id_${store.length + 1}';
    final fileName = request.fileName ?? 'sample.bin';
    final task = DownloadTask(
      taskId: id,
      url: request.url,
      saveDirectory: request.saveDirectory,
      fileName: fileName,
      savePath: '${request.saveDirectory}/$fileName',
      status: DownloadStatus.queued,
      group: request.group,
      priority: request.priority,
      conflictResolution: request.conflictResolution,
    );
    store[id] = task;
    controller.add(task);
    return task;
  }

  @override
  Future<List<DownloadTask>> enqueueAll(List<DownloadRequest> requests) async {
    final out = <DownloadTask>[];
    for (final req in requests) {
      out.add(await enqueue(req));
    }
    return out;
  }

  @override
  Future<DownloadTask?> pause(String taskId) async {
    final existing = store[taskId];
    if (existing == null) return null;
    final updated = DownloadTask.fromMap(<Object?, Object?>{
      ...existing.toMap(),
      'status': 'paused',
    });
    store[taskId] = updated;
    controller.add(updated);
    return updated;
  }

  @override
  Future<DownloadTask?> resume(String taskId) async {
    final existing = store[taskId];
    if (existing == null) return null;
    final updated = DownloadTask.fromMap(<Object?, Object?>{
      ...existing.toMap(),
      'status': 'running',
    });
    store[taskId] = updated;
    controller.add(updated);
    return updated;
  }

  @override
  Future<DownloadTask?> cancel(
    String taskId, {
    bool deletePartialFile = true,
  }) async {
    final existing = store[taskId];
    if (existing == null) return null;
    final updated = DownloadTask.fromMap(<Object?, Object?>{
      ...existing.toMap(),
      'status': 'canceled',
    });
    store[taskId] = updated;
    controller.add(updated);
    return updated;
  }

  @override
  Future<DownloadTask?> retry(String taskId) async => resume(taskId);

  @override
  Future<bool> removeTask(String taskId, {bool deleteFile = false}) async {
    return store.remove(taskId) != null;
  }

  @override
  Future<List<DownloadTask>> pauseAll({String? group}) async {
    final out = <DownloadTask>[];
    for (final id in store.keys.toList()) {
      final p = await pause(id);
      if (p != null) out.add(p);
    }
    return out;
  }

  @override
  Future<List<DownloadTask>> resumeAll({String? group}) async {
    final out = <DownloadTask>[];
    for (final id in store.keys.toList()) {
      final r = await resume(id);
      if (r != null) out.add(r);
    }
    return out;
  }

  @override
  Future<List<DownloadTask>> cancelAll({
    String? group,
    bool deletePartialFiles = true,
  }) async {
    final out = <DownloadTask>[];
    for (final id in store.keys.toList()) {
      final c = await cancel(id, deletePartialFile: deletePartialFiles);
      if (c != null) out.add(c);
    }
    return out;
  }

  @override
  Future<int> clearCompleted({String? group, bool deleteFiles = false}) async {
    final ids = store.values
        .where((t) => t.status == DownloadStatus.completed)
        .map((t) => t.taskId)
        .toList();
    for (final id in ids) {
      store.remove(id);
    }
    return ids.length;
  }

  @override
  Future<DownloadTask?> getTask(String taskId) async => store[taskId];

  @override
  Future<List<DownloadTask>> getAllTasks({String? group}) async =>
      store.values.toList();
}

void main() {
  final XueHuaNaviteBackgroundDownloaderPlatform initialPlatform =
      XueHuaNaviteBackgroundDownloaderPlatform.instance;

  test(
    '$MethodChannelXueHuaNaviteBackgroundDownloader is the default instance',
    () {
      expect(
        initialPlatform,
        isInstanceOf<MethodChannelXueHuaNaviteBackgroundDownloader>(),
      );
    },
  );

  test(
    'Full lifecycle via XueHuaNaviteBackgroundDownloader controller',
    () async {
      final fakePlatform = FakeXueHuaBackgroundDownloaderPlatform();
      XueHuaNaviteBackgroundDownloaderPlatform.instance = fakePlatform;
      final downloader = XueHuaNaviteBackgroundDownloader.instance;

      await downloader.configure(const DownloaderConfig(maxConcurrentTasks: 4));
      expect(fakePlatform.lastConfig?.maxConcurrentTasks, 4);

      final caps = await downloader.getCapabilities();
      expect(caps.supportsPauseResume, isTrue);

      expect(
        () => downloader.enqueue(
          const DownloadRequest(url: '   ', saveDirectory: '/tmp'),
        ),
        throwsArgumentError,
      );

      final created = await downloader.enqueue(
        const DownloadRequest(
          url: 'https://example.com/archive.zip',
          saveDirectory: '/tmp/downloads',
          fileName: 'archive.zip',
          taskId: 'dl_1',
          priority: DownloadPriority.critical,
        ),
      );
      expect(created.taskId, 'dl_1');
      expect(created.status, DownloadStatus.queued);

      final paused = await downloader.pause('dl_1');
      expect(paused?.status, DownloadStatus.paused);

      final resumed = await downloader.resume('dl_1');
      expect(resumed?.status, DownloadStatus.running);

      final canceled = await downloader.cancel('dl_1');
      expect(canceled?.status, DownloadStatus.canceled);

      final removed = await downloader.removeTask('dl_1', deleteFile: true);
      expect(removed, isTrue);
    },
  );

  // v1.1.0 数据模型与枚举单元测试 / Unit tests for v1.1.0 models and enums.
  group('v1.1.0 models and enums', () {
    // 校验 MultipartDownloadConfig 默认值、copyWith、Map 往返及相等性契约。
    // Verifies MultipartDownloadConfig defaults, copyWith, map round-trip, and equality.
    test(
      'MultipartDownloadConfig defaults, copyWith, map round-trip, == and hashCode',
      () {
        const defaults = MultipartDownloadConfig();
        expect(defaults.enabled, isTrue);
        expect(defaults.threadsPerTask, 3);
        expect(defaults.minFileSizeBytes, 2 * 1024 * 1024);
        expect(defaults.minChunkSizeBytes, 512 * 1024);
        expect(defaults.maxChunkSizeBytes, 0);
        expect(defaults.probeStrategy, MultipartProbeStrategy.rangeGet);
        expect(defaults.chunkMaxRetries, 3);
        expect(defaults.retryBaseDelayMs, 500);
        expect(defaults.retryMaxDelayMs, 5000);
        expect(defaults.fallbackToSingleStream, isTrue);
        expect(defaults.validateRangeConsistency, isTrue);
        expect(defaults.preallocateFile, isTrue);

        final custom = defaults.copyWith(
          enabled: false,
          threadsPerTask: 6,
          minFileSizeBytes: 1024 * 1024,
          minChunkSizeBytes: 256 * 1024,
          maxChunkSizeBytes: 4 * 1024 * 1024,
          probeStrategy: MultipartProbeStrategy.headFirst,
          chunkMaxRetries: 5,
          retryBaseDelayMs: 250,
          retryMaxDelayMs: 8000,
          fallbackToSingleStream: false,
          validateRangeConsistency: false,
          preallocateFile: false,
        );

        final roundTripped = MultipartDownloadConfig.fromMap(custom.toMap());
        expect(roundTripped, equals(custom));
        expect(roundTripped.hashCode, equals(custom.hashCode));
        expect(roundTripped, isNot(equals(defaults)));
        expect(MultipartDownloadConfig.fromMap(null), equals(defaults));
      },
    );

    // 校验 DownloadChunk 的字节计算、进度、完成态、边界区间及序列化契约。
    // Verifies DownloadChunk byte math, progress, completion, invalid bounds, and serialization.
    test(
      'DownloadChunk computes totalBytes, progress, isCompleted and round-trips',
      () {
        const chunk = DownloadChunk(
          index: 1,
          startByte: 1000,
          endByte: 1999,
          downloadedBytes: 500,
          status: DownloadChunkStatus.running,
          retryCount: 1,
        );
        expect(chunk.totalBytes, 1000);
        expect(chunk.progress, closeTo(0.5, 1e-9));
        expect(chunk.isCompleted, isFalse);

        final doneByStatus = chunk.copyWith(
          status: DownloadChunkStatus.completed,
        );
        expect(doneByStatus.isCompleted, isTrue);

        final doneByBytes = chunk.copyWith(downloadedBytes: 1000);
        expect(doneByBytes.isCompleted, isTrue);
        expect(doneByBytes.progress, 1.0);

        const invalidRange = DownloadChunk(index: 2, startByte: 100, endByte: 50);
        expect(invalidRange.totalBytes, 0);
        expect(invalidRange.progress, 0.0);
        expect(invalidRange.isCompleted, isFalse);

        final roundTripped = DownloadChunk.fromMap(chunk.toMap());
        expect(roundTripped, equals(chunk));
        expect(roundTripped.hashCode, equals(chunk.hashCode));
        expect(doneByBytes, isNot(equals(chunk)));
      },
    );

    // 校验 DownloaderConfig v1.1.0 默认值、Map 往返以及无序 defaultHeaders 哈希契约。
    // Verifies DownloaderConfig v1.1.0 defaults, round-trip, and order-independent defaultHeaders hashing.
    test(
      'DownloaderConfig defaults, map round-trip, and order-independent defaultHeaders == / hashCode',
      () {
        const defaults = DownloaderConfig();
        expect(defaults.userAgent, 'XueHuaNativeBackgroundDownloader/1.2.0');
        expect(defaults.maxTotalConnections, 12);
        expect(defaults.maxBytesPerSecond, 0);
        expect(defaults.bufferSizeBytes, 64 * 1024);
        expect(defaults.checkDiskSpace, isTrue);
        expect(defaults.maxRedirects, 10);
        expect(defaults.multipartConfig, const MultipartDownloadConfig());

        final updated = defaults.copyWith(
          maxConcurrentTasks: 4,
          maxTotalConnections: 20,
          maxBytesPerSecond: 512 * 1024,
          bufferSizeBytes: 128 * 1024,
          checkDiskSpace: false,
          maxRedirects: 6,
          multipartConfig: const MultipartDownloadConfig(threadsPerTask: 5),
          defaultHeaders: const <String, String>{'X-A': '1', 'X-B': '2'},
        );
        final roundTripped = DownloaderConfig.fromMap(updated.toMap());
        expect(roundTripped, equals(updated));
        expect(roundTripped.hashCode, equals(updated.hashCode));
        expect(DownloaderConfig.fromMap(null), equals(defaults));

        const headersOrderA = DownloaderConfig(
          defaultHeaders: <String, String>{
            'Authorization': 'Bearer abc',
            'X-Trace': '123',
            'Accept': '*/*',
          },
        );
        const headersOrderB = DownloaderConfig(
          defaultHeaders: <String, String>{
            'Accept': '*/*',
            'Authorization': 'Bearer abc',
            'X-Trace': '123',
          },
        );
        const headersDifferent = DownloaderConfig(
          defaultHeaders: <String, String>{
            'Accept': '*/*',
            'Authorization': 'Bearer other',
            'X-Trace': '123',
          },
        );
        expect(headersOrderA, equals(headersOrderB));
        expect(headersOrderA.hashCode, equals(headersOrderB.hashCode));
        expect(headersOrderA, isNot(equals(headersDifferent)));
      },
    );

    // 校验 DownloadRequest 新增单任务覆写字段的 copyWith 与 toMap 序列化。
    // Verifies DownloadRequest v1.1.0 per-task override fields in copyWith and toMap.
    test('DownloadRequest copyWith and toMap include v1.1.0 fields', () {
      const base = DownloadRequest(
        url: 'https://example.com/file.bin',
        saveDirectory: '/tmp/downloads',
      );
      final req = base.copyWith(
        multipartConfig: const MultipartDownloadConfig(
          threadsPerTask: 4,
          probeStrategy: MultipartProbeStrategy.headOnly,
        ),
        maxBytesPerSecond: 256 * 1024,
        retryBaseDelayMs: 300,
        expectedFileSize: 8 * 1024 * 1024,
      );
      final map = req.toMap();
      expect(map['maxBytesPerSecond'], 256 * 1024);
      expect(map['retryBaseDelayMs'], 300);
      expect(map['expectedFileSize'], 8 * 1024 * 1024);
      final mpMap = map['multipartConfig'] as Map<Object?, Object?>?;
      expect(mpMap, isNotNull);
      expect(mpMap!['threadsPerTask'], 4);
      expect(mpMap['probeStrategy'], 'headOnly');
    });

    // 校验 DownloadTask.fromMap 对 v1.0.x 旧持久化格式的向下兼容性。
    // Verifies DownloadTask.fromMap backward compatibility with legacy v1.0.x payloads.
    test(
      'DownloadTask.fromMap remains backward-compatible with legacy v1.0.x maps',
      () {
        final legacy = DownloadTask.fromMap(<Object?, Object?>{
          'taskId': 'legacy_v10',
          'url': 'https://example.com/old.zip',
          'saveDirectory': '/tmp',
          'fileName': 'old.zip',
          'savePath': '/tmp/old.zip',
          'status': 'paused',
          'downloadedBytes': 250,
          'totalBytes': 1000,
        });
        expect(legacy.taskId, 'legacy_v10');
        expect(legacy.status, DownloadStatus.paused);
        expect(legacy.isMultipart, isFalse);
        expect(legacy.chunkCount, 1);
        expect(legacy.activeChunkCount, 0);
        expect(legacy.chunks, isEmpty);
      },
    );

    // 校验 MultipartProbeStrategy 与 DownloadChunkStatus 的合法值及未知值回退解析。
    // Verifies MultipartProbeStrategy.fromWire and DownloadChunkStatus.fromWire parsing and fallbacks.
    test(
      'MultipartProbeStrategy.fromWire and DownloadChunkStatus.fromWire handle valid and unknown values',
      () {
        expect(
          MultipartProbeStrategy.fromWire('rangeGet'),
          MultipartProbeStrategy.rangeGet,
        );
        expect(
          MultipartProbeStrategy.fromWire('headFirst'),
          MultipartProbeStrategy.headFirst,
        );
        expect(
          MultipartProbeStrategy.fromWire('headOnly'),
          MultipartProbeStrategy.headOnly,
        );
        expect(
          MultipartProbeStrategy.fromWire('unknown_value'),
          MultipartProbeStrategy.rangeGet,
        );
        expect(
          MultipartProbeStrategy.fromWire(null),
          MultipartProbeStrategy.rangeGet,
        );

        expect(
          DownloadChunkStatus.fromWire('pending'),
          DownloadChunkStatus.pending,
        );
        expect(
          DownloadChunkStatus.fromWire('running'),
          DownloadChunkStatus.running,
        );
        expect(
          DownloadChunkStatus.fromWire('paused'),
          DownloadChunkStatus.paused,
        );
        expect(
          DownloadChunkStatus.fromWire('completed'),
          DownloadChunkStatus.completed,
        );
        expect(
          DownloadChunkStatus.fromWire('failed'),
          DownloadChunkStatus.failed,
        );
        expect(
          DownloadChunkStatus.fromWire('unknown_chunk_status'),
          DownloadChunkStatus.pending,
        );
        expect(
          DownloadChunkStatus.fromWire(null),
          DownloadChunkStatus.pending,
        );
      },
    );
  });
}
