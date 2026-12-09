#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_MULTIPART_CONFIG_RECORD_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_MULTIPART_CONFIG_RECORD_H_

#include <flutter/standard_method_codec.h>

#include <cstdint>
#include <string>

namespace xue_hua_navite_background_downloader {

/**
 * @brief 分片多线程下载配置记录 / Native multipart download configuration record.
 */
struct MultipartConfigRecord {
  bool enabled = true;
  int threads_per_task = 3;
  int64_t min_file_size_bytes = 2LL * 1024LL * 1024LL;
  int64_t min_chunk_size_bytes = 512LL * 1024LL;
  int64_t max_chunk_size_bytes = 0;
  std::string probe_strategy = "rangeGet";
  int chunk_max_retries = 3;
  int64_t retry_base_delay_ms = 500;
  int64_t retry_max_delay_ms = 5000;
  bool fallback_to_single_stream = true;
  bool validate_range_consistency = true;
  bool preallocate_file = true;

  static MultipartConfigRecord FromMap(const flutter::EncodableMap* map);
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_MULTIPART_CONFIG_RECORD_H_
