#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_MULTIPART_CONFIG_RECORD_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_MULTIPART_CONFIG_RECORD_H_

#include <flutter_linux/flutter_linux.h>

#include <algorithm>
#include <cstdint>
#include <string>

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

  /** @brief 从 FlValue 映射解析并钳位分片配置 / Parses and clamps config from FlValue map. */
  static MultipartConfigRecord FromFlValue(FlValue* map) {
    MultipartConfigRecord cfg;
    if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return cfg;
    cfg.enabled = GetFlBool(map, "enabled", true);
    cfg.threads_per_task = std::clamp<int>(
        static_cast<int>(GetFlInt(map, "threadsPerTask", 3)), 1, 16);
    cfg.min_file_size_bytes = std::max<int64_t>(
        0, GetFlInt(map, "minFileSizeBytes", 2LL * 1024LL * 1024LL));
    cfg.min_chunk_size_bytes =
        std::max<int64_t>(1, GetFlInt(map, "minChunkSizeBytes", 512LL * 1024LL));
    cfg.max_chunk_size_bytes =
        std::max<int64_t>(0, GetFlInt(map, "maxChunkSizeBytes", 0));
    cfg.probe_strategy = GetFlString(map, "probeStrategy", "rangeGet");
    cfg.chunk_max_retries =
        std::max<int>(0, static_cast<int>(GetFlInt(map, "chunkMaxRetries", 3)));
    cfg.retry_base_delay_ms =
        std::max<int64_t>(100, GetFlInt(map, "retryBaseDelayMs", 500));
    cfg.retry_max_delay_ms = std::max<int64_t>(
        cfg.retry_base_delay_ms, GetFlInt(map, "retryMaxDelayMs", 5000));
    cfg.fallback_to_single_stream =
        GetFlBool(map, "fallbackToSingleStream", true);
    cfg.validate_range_consistency =
        GetFlBool(map, "validateRangeConsistency", true);
    cfg.preallocate_file = GetFlBool(map, "preallocateFile", true);
    return cfg;
  }
};


#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_MULTIPART_CONFIG_RECORD_H_
