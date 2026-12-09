#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_TRANSFER_SINGLE_CURL_CONTEXT_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_TRANSFER_SINGLE_CURL_CONTEXT_H_

#include <atomic>
#include <cstdint>
#include <fstream>
#include <string>

class BandwidthLimiter;
class LinuxDownloaderEngine;

/**
 * @brief libcurl 单流下载回调上下文 / libcurl single-stream callback context.
 */
struct SingleCurlContext {
  LinuxDownloaderEngine* engine = nullptr;
  std::string task_id;
  std::ofstream* ofs = nullptr;
  int64_t offset = 0;
  int64_t interval_ms = 250;
  int64_t last_emit_ms = 0;
  int64_t last_bytes = 0;
  double smoothed_speed = 0.0;
  std::atomic<bool>* stop_flag = nullptr;
  BandwidthLimiter* task_limiter = nullptr;
};

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_TRANSFER_SINGLE_CURL_CONTEXT_H_
