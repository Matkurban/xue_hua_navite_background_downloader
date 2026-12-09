#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_TRANSFER_SINGLE_CURL_CONTEXT_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_TRANSFER_SINGLE_CURL_CONTEXT_H_

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace xue_hua_linux_downloader {

class BandwidthLimiter;
class LinuxDownloaderEngine;

/**
 * @brief libcurl 单流下载回调上下文 / libcurl single-stream callback context.
 */
struct SingleCurlContext {
  LinuxDownloaderEngine* engine = nullptr;
  std::string task_id;
  std::filesystem::path part_path;
  std::ofstream* ofs = nullptr;
  int64_t initial_offset = 0;
  int64_t offset = 0;
  bool range_requested = false;
  bool stream_opened = false;
  int status_code = 0;
  bool header_ok = true;
  bool saw_valid_content_range = false;
  bool server_restarted = false;
  bool write_failed = false;
  std::string etag;
  std::string last_modified;
  std::string expected_etag;
  std::string expected_last_modified;
  std::string content_type;
  std::string accept_ranges;
  int64_t content_length = -1;
  int64_t expected_total = -1;
  int64_t interval_ms = 250;
  int64_t last_emit_ms = 0;
  int64_t last_bytes = 0;
  double smoothed_speed = 0.0;
  std::atomic<bool>* stop_flag = nullptr;
  BandwidthLimiter* task_limiter = nullptr;
};

}  // namespace xue_hua_linux_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_TRANSFER_SINGLE_CURL_CONTEXT_H_
