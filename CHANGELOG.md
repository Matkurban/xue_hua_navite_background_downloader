## 1.2.1

- handle async task queue execution and improve error resilience across platforms

## 1.2.0

* Cross-platform bug fixes (Android, iOS, macOS, Windows, Linux):
  - Fixed `autoResumeOnStartup: true` failing to resume tasks interrupted on startup across all five platforms.
  - Fixed `uniqueName` concurrent path collisions by checking existing target files, `.part`, `.part.meta`, and paths reserved by non-terminal tasks (including worker-side conflict resolution on Windows and Linux).
  - Hardened `sanitizeFileName` against `"."`, `".."`, path traversal, ASCII control characters, and Windows trailing dots/spaces, with strict save-directory containment checks.
  - Enforced RFC 9110 `If-Range` strong validator rules across all platforms (rejecting weak `W/` ETags and falling back to `Last-Modified`), plus `SidecarMetadata` chunk index continuity validation.
* Platform-specific fixes & packaging updates:
  - Android: resolved multipart pause/cancel AB-BA deadlock, premature `RandomAccessFile` closure, `.part.meta` resurrection, and `pauseInternal`/`scheduleQueue` races; updated `mockito-core` to `5.18.0` and removed deprecated `package` attribute from `AndroidManifest.xml`.
  - iOS & macOS: guarded `UNUserNotificationCenter.current()` on macOS outside `.app` bundles, stripped sensitive headers on cross-origin redirects, enforced retry backoff (`retryNotBeforeMs`), detected single-stream premature EOF, switched finalization to atomic `replaceItemAt`, and declared required disk-space/file-timestamp APIs in `PrivacyInfo.xcprivacy`.
  - Windows: removed all C++ `try`/`catch` and throwing `std::sto*` calls for `/D_HAS_EXCEPTIONS=0` and `/W4 /WX` compliance.
  - Linux: decoupled GObject bridge from `LinuxDownloaderEngine` and extracted all curl callback contexts.
* Architecture & version sync:
  - Refactored `lib/` and all five native platforms (main and test sources) to strict One-Type-Per-File layered architecture with 100% backward-compatible public APIs and updated default `User-Agent` to `XueHuaNativeBackgroundDownloader/1.2.0`.

## 1.1.1

  - Expanded automated test coverage with Dart v1.1.0 model/enum unit tests (`MultipartDownloadConfig`, `DownloadChunk`, `DownloaderConfig`, `DownloadRequest`, legacy `DownloadTask.fromMap`, and wire enum fallbacks), 7 deterministic Android JUnit 5 local-`HttpServer` multipart tests, and `example/integration_test` local-`HttpServer` parallel multipart, pause/resume, and fallback tests.

## 1.1.0

- **5-Platform Native Multipart (Chunked) Download Engine**:
  - Enabled by default (`enabled = true`, `threadsPerTask = 3`) across **Android (Kotlin)**, **iOS (Swift)**, **macOS (Swift)**, **Windows (C++ WinHTTP)**, and **Linux (C++ libcurl)**.
  - Implements zero-off-by-one chunk planning (even split & work-stealing chunk pool up to 1024 chunks), Range capability probing (`rangeGet` with direct `200 OK` stream reuse, `headFirst`, `headOnly`), `Accept-Encoding: identity`, and thread-safe positional writes (`FileChannel.write(buf, pos)` on Android, `pwrite` + `pthread_rwlock_t` on Apple, per-chunk Win32 `CreateFileW`/`SetFilePointerEx`/`WriteFile` on Windows, and POSIX `pwrite` on Linux) with zero merge step and 1x disk space.
  - Adds atomic `.part.meta` sidecar persistence for accurate chunk-level pause/resume checkpoints without preallocation progress inflation, `If-Range`/`ETag`/`Last-Modified` consistency validation with automatic reset on remote file change, and per-chunk exponential backoff retries.
- **Production-Grade Extended Configuration & Observability**:
  - Added `MultipartProbeStrategy`, `DownloadChunkStatus`, `MultipartDownloadConfig`, and `DownloadChunk` models.
  - Extended `DownloaderConfig` with `multipartConfig`, `maxTotalConnections` (global HTTP connection permit pool), `maxBytesPerSecond` (global token-bucket bandwidth throttling), `bufferSizeBytes`, `checkDiskSpace` (pre-download free-space check returning `insufficient_storage`), and `maxRedirects`; updated default `userAgent` to `XueHuaNativeBackgroundDownloader/1.1.0`.
  - Extended `DownloadRequest` with per-task overrides (`multipartConfig`, `maxBytesPerSecond`, `retryBaseDelayMs`, `expectedFileSize`).
  - Extended `DownloadTask` (`isMultipart`, `chunkCount`, `activeChunkCount`, `chunks`) and `DownloaderCapabilities` (`supportsMultipartDownload`, `maxThreadsPerTask`, `supportsBandwidthThrottling`) with full backward compatibility.
- **Documentation, Bilingual Comments & Tests**:
  - Added comprehensive Chinese/English bilingual API documentation comments across Dart (`///`), Kotlin (`/** */`), Swift (`///`), and C++ (`/** */`).
  - Updated example dashboard with Multipart Download toggle, Threads Per Task slider, capability chip, and per-chunk progress visualization while preserving all `flutter_driver` keys and assertions.

## 1.0.10

- Android: refactor `XueHuaDownloadForegroundService` and `XueHuaNaviteBackgroundDownloaderPlugin` lifecycle coordination to prevent `ForegroundServiceDidNotStartInTimeException`, Android 12+ `BackgroundServiceStartNotAllowedException`, and foreground service leaks (never send `ACTION_STOP` when idle, update summary notifications in place while running, serialize stops onto the main thread with state double-checking, defer stops until `startForeground()` fulfills the system contract, return `START_NOT_STICKY`, handle null intents and `startForeground()` errors via `stopSelf(startId)`, and override Android 15+ `onTimeout(startId, fgsType)`).
- Android: queue concurrent `requestNotificationPermission` callbacks onto a single system prompt, complete each `MethodChannel.Result` at most once, settle pending permission requests with `false` in `onDetachedFromActivity()` / `onDetachedFromEngine()`, offload `pause`/`resume`/`pauseAll`/`resumeAll` worker exit waits to a background single-thread executor with `CountDownLatch` and error fallback, revalidate task state after pause/resume waits, guard `NotificationManager` lookups against null, prevent worker/executor respawn after `onDetachedFromEngine()`, synchronize task snapshots, and write persisted task JSON atomically via temporary file replacement.
- Android: expand JUnit 5 unit tests (13 tests) covering foreground service start/stop races, queued secondary starts, stop-vs-restart interleaving, in-place notification updates, fast worker completion/failure, null intents, `startForeground()` errors, `onTimeout`, concurrent/detached notification permission callbacks, pause-vs-cancel preemption, control error handling, and post-detach scheduling.
- Windows: snapshot configuration fields under `state_mutex_` before WinHTTP transfers, manage worker thread lifetimes instead of detaching raw `this`, keep `hSession`/`hConnect` worker-local while canceling in-flight `hRequest` handles outside `state_mutex_`, identity-check `active_stop_flags_` cleanup without prematurely erasing on re-enqueue, drop non-platform-thread event fallback, guard `std::stoll` persistence parsing, write task persistence atomically via temporary file replacement, and dispatch `Shell_NotifyIconW` notifications on the platform thread with a 10-second auto-cleanup timer.
- Linux: fix unlocked reads of `user_agent_` / timeout settings in `RunWorker`, initialize libcurl once via `std::call_once(curl_global_init)`, compute file checksums outside `mu_` to avoid blocking the GTK main thread, fix `RetryLocked` and identity-checked `active_stops_` cleanup without prematurely erasing on re-enqueue, replace detached threads with managed worker threads joined on shutdown, guard `std::stoll` persistence parsing, and use atomic temporary-file replacement in `PersistLocked()`.
- macOS & iOS: switch `computeChecksum` to 64 KB streaming chunk reads for `SHA256` and `Insecure.MD5` to avoid high memory usage / Jetsam on large files, synchronize `NWPathMonitor` updates onto `stateQueue`, and align podspec `s.version` to `1.0.10`.

## 1.0.9

- Tests: expand example integration coverage (notification permission, enqueueAll/watchGroup, watchTask, pauseAll/resumeAll/cancelAll, retry, clearCompleted, uniqueName, POST) and add `test_driver/integration_test.dart` for flutter drive.
- iOS: route simulator checks through flutter drive via `example/tool/run_ios_simulator_tests.sh`.
- Build: treat warnings as errors on Apple podspecs and Android Kotlin (`allWarningsAsErrors`).

## 1.0.8

- Android: harden pause/resume so the worker fully stops before pause returns and stale workers cannot block resume.
- Android/example: AGP 9.1.1.
- Tests: stabilize Android integ pause/resume (Cloudflare URLs + getTask diagnostics) and relax flutter_driver pause progress byte equality.

## 1.0.7

* `getCapabilities()` reports `taskStorePath`, the absolute path of the persisted task queue. Apple platforms use Application Support `xue_hua_background_downloader/tasks.json`. Android uses `filesDir/xue_hua_downloader_tasks.json`. Linux and Windows keep `xue_hua_downloader_tasks.tsv` in the default download directory. The field defaults to empty when an older engine omits it.
* Example: the `getAllTasks` integration check reads `taskStorePath` instead of assuming the desktop TSV layout. The checksum case hashes with `package:crypto` so it can run on iOS, where `Process` is unavailable.
* Example: phone-width layouts build the dashboard in one scroll view, and `flutter_driver` scrolls each control into view, dismisses the software keyboard, and waits longer for keys. The iOS simulator uses the same script as macOS, Windows, and Linux. Run it with `example/tool/run_ios_simulator_tests.sh`.

## 1.0.6

* Windows: deliver EventChannel task updates on the platform thread. Progress, completion, and the running transition scheduled when a worker exits were sent from the download thread, so Flutter logged `events` as a non-platform-thread channel and could drop the update. Pause, resume, cancel, and progress still emit the same payloads. Linux continues to marshal with `g_idle_add`.
* Example: `run_desktop_tests.ps1` passes `--device-id=windows` inside an argument array. PowerShell was binding `-d` to `-Debug`, so the script did not target Windows.
* Example: document a short checkout or `C:\bgdl` junction. Long `StudioProjects` paths still overflow MSBuild `.tlog` `MAX_PATH`. Windows native googletest stays `if(FALSE)`.

## 1.0.5

* Linux: apply `skip` and `fail` when the destination already exists, compare checksums without case sensitivity, send per-request headers and `defaultHeaders`, and honor `notificationConfig.enabled` plus `title`. HTTP status failures are reported as `http_error` with the status code. Connect timeout, low-speed abort, and `CURLOPT_NOSIGNAL` are set on the transfer.
* Linux and Windows: a task keeps its concurrency slot until the worker exits, so pause or resume does not start a second writer on the same partial file. A worker that finishes after the task leaves `running` does not mark it completed or failed. Windows progress events after pause are ignored.
* Example: `flutter_driver` drives configure, enqueue, group filters, the queue, pause, resume, batch, and cancel. Keys are the same on Linux and Windows. Integration coverage adds skip/fail, checksum, custom headers, HTTP 404, and `getAllTasks`. Use `example/tool/run_desktop_tests.sh` or `example/tool/run_desktop_tests.ps1`, which runs each integration file in its own process.
* Windows native googletest stays disabled with `if(FALSE)` so the MAX_PATH guard is unchanged.

## 1.0.4

* Windows: fix CMake configure error (`if(FALSE AND)` / unknown arguments) when the native googletest block stays disabled for MAX_PATH. The block remains off; re-enable with `if(${include_${PROJECT_NAME}_tests})` once paths allow.

## 1.0.3

* Shorten the pubspec `description` to 165 characters (within pub.dev's 60-180 range) so the package scores a valid `pubspec.yaml`.

## 1.0.2

* Linux: pin googletest to v1.15.2 so plugin unit-test FetchContent configures under CMake 4.x.
* Example: make download API integration verification test platform-aware (Linux libcurl + Windows WinHTTP).

## 1.0.1

* Windows: fix MSVC build under CMake 4.x / VS 2026 (NOMINMAX/std::min/std::max, 	olower C4244, googletest pin).
* Windows: avoid MAX_PATH failures from the long googletest unit-test target under deep Flutter build trees.
* Example: replace dead GitHub raw preset URL (HTTP 404) with httpbin.org/bytes/65536.
* Example: add Windows download API integration verification test.
## 1.0.0

* Initial stable release of `xue_hua_navite_background_downloader`.
* Native multi-task background download manager across Android, iOS, macOS, Windows, and Linux.
* Local disk task persistence across app restarts with automatic state recovery.
* HTTP `Range` (`206 Partial Content`) and native `resumeData` pause/resume support with `.part` temporary files.
* Built-in system notification progress display across mobile and desktop platforms.
* Priority-based concurrent download scheduling (`low`, `normal`, `high`, `critical`).
* File conflict resolution policies (`overwrite`, `uniqueName`, `skip`, `fail`).
* Optional file integrity verification (`MD5` and `SHA-256`).
* Real-time throttled progress stream with download speed (`bytesPerSecond`) and ETA calculation.
* Bundled AI coding agent skill (`skills/xue_hua_navite_background_downloader-usage/SKILL.md`).
