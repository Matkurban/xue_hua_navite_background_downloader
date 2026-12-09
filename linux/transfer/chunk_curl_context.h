#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_TRANSFER_CHUNK_CURL_CONTEXT_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_TRANSFER_CHUNK_CURL_CONTEXT_H_

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace xue_hua_linux_downloader {

class BandwidthLimiter;
struct ChunkRecord;
class LinuxDownloaderEngine;
struct MultipartConfigRecord;
struct SidecarMetadata;
struct WorkerStopControl;

/**
 * @brief libcurl 分片下载回调上下文 / libcurl multipart chunk callback context.
 */
struct ChunkCurlContext {
  LinuxDownloaderEngine* engine = nullptr;
  int fd = -1;
  ChunkRecord* chunk = nullptr;
  int64_t chunk_total = 0;
  int64_t local_chunk_dl = 0;
  int64_t expected_range_start = 0;
  const SidecarMetadata* state = nullptr;
  const MultipartConfigRecord* mp = nullptr;
  std::atomic<int64_t>* total_dl = nullptr;
  std::atomic<int>* active_chunks = nullptr;
  WorkerStopControl* stop_ctrl = nullptr;
  std::atomic<bool>* abort_mp = nullptr;
  std::atomic<bool>* remote_changed = nullptr;
  std::mutex* mp_mu = nullptr;
  std::string task_id;
  std::string save_path;
  int64_t interval_ms = 250;
  int64_t* last_emit_ms = nullptr;
  int64_t* last_emit_bytes = nullptr;
  int64_t* last_meta_ms = nullptr;
  int64_t* last_meta_bytes = nullptr;
  double* smoothed_speed = nullptr;
  BandwidthLimiter* task_limiter = nullptr;
  int status_code = 0;
  bool header_ok = true;
  bool saw_valid_content_range = false;
  bool write_failed = false;
};

}  // namespace xue_hua_linux_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_TRANSFER_CHUNK_CURL_CONTEXT_H_
