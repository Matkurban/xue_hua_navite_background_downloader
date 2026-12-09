#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_TRANSFER_PROBE_HEADER_CONTEXT_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_TRANSFER_PROBE_HEADER_CONTEXT_H_

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace xue_hua_linux_downloader {

class BandwidthLimiter;
class LinuxDownloaderEngine;

/**
 * @brief libcurl 分片能力探测与 200 响应流复用上下文 / libcurl probe and 200 stream-reuse context.
 */
struct ProbeHeaderContext {
  LinuxDownloaderEngine* engine = nullptr;
  std::string task_id;
  std::string save_dir;
  std::string save_path;
  std::filesystem::path part_path;
  bool check_disk = true;
  int status_code = 0;
  std::string content_range;
  std::string accept_ranges;
  std::string etag;
  std::string last_modified;
  std::string content_type;
  int64_t content_length = -1;
  std::ofstream* stream_reuse_ofs = nullptr;
  bool reuse_200 = false;
  bool disk_space_error = false;
  bool write_error = false;
  bool fallback_allowed = true;
  std::atomic<bool>* stop_flag = nullptr;
  BandwidthLimiter* task_limiter = nullptr;
  int64_t interval_ms = 250;
  int64_t downloaded = 0;
  int64_t last_emit_ms = 0;
  int64_t last_emit_bytes = 0;
  double smoothed_speed = 0.0;
};

}  // namespace xue_hua_linux_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_TRANSFER_PROBE_HEADER_CONTEXT_H_
