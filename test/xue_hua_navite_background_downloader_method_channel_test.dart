import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:xue_hua_navite_background_downloader/xue_hua_navite_background_downloader.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  final MethodChannelXueHuaNaviteBackgroundDownloader platform =
      MethodChannelXueHuaNaviteBackgroundDownloader();
  const MethodChannel channel = MethodChannel(
    'com.kurban.xue_hua_navite_background_downloader/methods',
  );

  final List<MethodCall> log = <MethodCall>[];

  setUp(() {
    log.clear();
    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger
        .setMockMethodCallHandler(channel, (MethodCall methodCall) async {
          log.add(methodCall);
          switch (methodCall.method) {
            case 'configure':
              return null;
            case 'getCapabilities':
              return <String, Object?>{
                'platform': 'macos',
                'nativeEngine': 'URLSession + NSProcessInfo Activity',
                'supportsBackgroundExecution': true,
                'supportsPauseResume': true,
                'supportsSystemNotifications': true,
                'supportsPersistence': true,
                'supportsChecksumVerification': true,
                'supportsNetworkConstraints': true,
                'defaultDownloadDirectory': '/tmp/downloads',
                'taskStorePath':
                    '/tmp/xue_hua_background_downloader/tasks.json',
                'supportsMultipartDownload': true,
                'maxThreadsPerTask': 16,
                'supportsBandwidthThrottling': true,
              };
            case 'requestNotificationPermission':
              return true;
            case 'enqueue':
              final args = methodCall.arguments as Map<Object?, Object?>;
              return <String, Object?>{
                'taskId': args['taskId'] ?? 'task_1',
                'url': args['url'],
                'saveDirectory': '/tmp/downloads',
                'fileName': args['fileName'] ?? 'file.bin',
                'savePath': '/tmp/downloads/${args['fileName'] ?? 'file.bin'}',
                'status': 'queued',
                'group': args['group'] ?? 'default',
                'priority': args['priority'] ?? 'normal',
                'conflictResolution': args['conflictResolution'] ?? 'overwrite',
                'downloadedBytes': 0,
                'totalBytes': 1024,
                'progress': 0.0,
                'bytesPerSecond': 0.0,
                'estimatedRemainingMs': -1,
                'supportsResume': true,
                'createdAtMs': 1700000000000,
                'updatedAtMs': 1700000000000,
                'isMultipart': true,
                'chunkCount': 3,
                'activeChunkCount': 0,
                'chunks': <Object?>[
                  <String, Object?>{
                    'index': 0,
                    'startByte': 0,
                    'endByte': 341,
                    'downloadedBytes': 0,
                    'status': 'pending',
                    'retryCount': 0,
                  },
                ],
              };
            case 'pause':
              return <String, Object?>{
                'taskId': 'task_1',
                'url': 'https://example.com/file.bin',
                'saveDirectory': '/tmp/downloads',
                'fileName': 'file.bin',
                'savePath': '/tmp/downloads/file.bin',
                'status': 'paused',
                'downloadedBytes': 512,
                'totalBytes': 1024,
                'progress': 0.5,
              };
            case 'resume':
              return <String, Object?>{
                'taskId': 'task_1',
                'url': 'https://example.com/file.bin',
                'saveDirectory': '/tmp/downloads',
                'fileName': 'file.bin',
                'savePath': '/tmp/downloads/file.bin',
                'status': 'queued',
                'downloadedBytes': 512,
                'totalBytes': 1024,
                'progress': 0.5,
              };
            case 'clearCompleted':
              return 2;
            default:
              return null;
          }
        });
  });

  tearDown(() {
    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger
        .setMockMethodCallHandler(channel, null);
  });

  test(
    'getCapabilities parses native capabilities including v1.1.0 fields',
    () async {
      final caps = await platform.getCapabilities();
      expect(caps.platform, 'macos');
      expect(caps.supportsPauseResume, isTrue);
      expect(caps.supportsPersistence, isTrue);
      expect(caps.defaultDownloadDirectory, '/tmp/downloads');
      expect(
        caps.taskStorePath,
        '/tmp/xue_hua_background_downloader/tasks.json',
      );
      expect(caps.supportsMultipartDownload, isTrue);
      expect(caps.maxThreadsPerTask, 16);
      expect(caps.supportsBandwidthThrottling, isTrue);
      expect(caps.toMap()['taskStorePath'], caps.taskStorePath);
      expect(caps.toMap()['supportsMultipartDownload'], isTrue);
    },
  );

  test('legacy capabilities map omits v1.1.0 fields safely', () {
    final caps = DownloaderCapabilities.fromMap(<Object?, Object?>{
      'platform': 'linux',
      'defaultDownloadDirectory': '/tmp/downloads',
    });
    expect(caps.taskStorePath, isEmpty);
    expect(caps.supportsMultipartDownload, isFalse);
    expect(caps.maxThreadsPerTask, 16);
    expect(caps.supportsBandwidthThrottling, isFalse);
    expect(caps.toMap()['taskStorePath'], isEmpty);
  });

  test(
    'configure sends v1.1.0 multipart and extended fields over channel',
    () async {
      await platform.configure(
        const DownloaderConfig(
          maxConcurrentTasks: 4,
          maxTotalConnections: 16,
          maxBytesPerSecond: 2 * 1024 * 1024,
          bufferSizeBytes: 128 * 1024,
          checkDiskSpace: false,
          maxRedirects: 6,
          multipartConfig: MultipartDownloadConfig(
            enabled: true,
            threadsPerTask: 4,
            probeStrategy: MultipartProbeStrategy.headFirst,
          ),
        ),
      );
      expect(log.length, 1);
      expect(log.first.method, 'configure');
      final args = log.first.arguments as Map<Object?, Object?>;
      expect(args['maxTotalConnections'], 16);
      expect(args['maxBytesPerSecond'], 2 * 1024 * 1024);
      expect(args['bufferSizeBytes'], 128 * 1024);
      expect(args['checkDiskSpace'], isFalse);
      expect(args['maxRedirects'], 6);
      final mp = args['multipartConfig'] as Map<Object?, Object?>;
      expect(mp['enabled'], isTrue);
      expect(mp['threadsPerTask'], 4);
      expect(mp['probeStrategy'], 'headFirst');
    },
  );

  test(
    'enqueue, pause, resume, and clearCompleted invoke method channel',
    () async {
      final task = await platform.enqueue(
        const DownloadRequest(
          url: 'https://example.com/file.bin',
          saveDirectory: '/tmp/downloads',
          fileName: 'file.bin',
          taskId: 'task_1',
          priority: DownloadPriority.high,
          multipartConfig: MultipartDownloadConfig(threadsPerTask: 3),
        ),
      );
      expect(task.taskId, 'task_1');
      expect(task.status, DownloadStatus.queued);
      expect(task.priority, DownloadPriority.high);
      expect(task.isMultipart, isTrue);
      expect(task.chunkCount, 3);
      expect(task.chunks.length, 1);

      final paused = await platform.pause('task_1');
      expect(paused?.status, DownloadStatus.paused);
      expect(paused?.downloadedBytes, 512);

      final resumed = await platform.resume('task_1');
      expect(resumed?.status, DownloadStatus.queued);

      final cleared = await platform.clearCompleted(deleteFiles: true);
      expect(cleared, 2);
      expect(log.map((c) => c.method), <String>[
        'enqueue',
        'pause',
        'resume',
        'clearCompleted',
      ]);
    },
  );
}
