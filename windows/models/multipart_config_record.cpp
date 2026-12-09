#include "models/multipart_config_record.h"

#include <algorithm>

namespace xue_hua_navite_background_downloader {

namespace {

bool ReadBool(const flutter::EncodableMap& map,
              const std::string& key,
              bool fallback) {
  auto it = map.find(flutter::EncodableValue(key));
  if (it != map.end() && std::holds_alternative<bool>(it->second)) {
    return std::get<bool>(it->second);
  }
  return fallback;
}

int ReadInt(const flutter::EncodableMap& map,
            const std::string& key,
            int fallback) {
  auto it = map.find(flutter::EncodableValue(key));
  if (it != map.end()) {
    if (std::holds_alternative<int32_t>(it->second)) {
      return std::get<int32_t>(it->second);
    }
    if (std::holds_alternative<int64_t>(it->second)) {
      return static_cast<int>(std::get<int64_t>(it->second));
    }
  }
  return fallback;
}

int64_t ReadInt64(const flutter::EncodableMap& map,
                  const std::string& key,
                  int64_t fallback) {
  auto it = map.find(flutter::EncodableValue(key));
  if (it != map.end()) {
    if (std::holds_alternative<int64_t>(it->second)) {
      return std::get<int64_t>(it->second);
    }
    if (std::holds_alternative<int32_t>(it->second)) {
      return static_cast<int64_t>(std::get<int32_t>(it->second));
    }
  }
  return fallback;
}

std::string ReadString(const flutter::EncodableMap& map,
                       const std::string& key,
                       const std::string& fallback) {
  auto it = map.find(flutter::EncodableValue(key));
  if (it != map.end() && std::holds_alternative<std::string>(it->second)) {
    return std::get<std::string>(it->second);
  }
  return fallback;
}

}  // namespace

MultipartConfigRecord MultipartConfigRecord::FromMap(
    const flutter::EncodableMap* map) {
  MultipartConfigRecord cfg;
  if (!map) return cfg;
  cfg.enabled = ReadBool(*map, "enabled", true);
  cfg.threads_per_task = std::clamp(ReadInt(*map, "threadsPerTask", 3), 1, 16);
  cfg.min_file_size_bytes = (std::max<int64_t>)(
      0, ReadInt64(*map, "minFileSizeBytes", 2LL * 1024LL * 1024LL));
  cfg.min_chunk_size_bytes = (std::max<int64_t>)(
      1, ReadInt64(*map, "minChunkSizeBytes", 512LL * 1024LL));
  cfg.max_chunk_size_bytes =
      (std::max<int64_t>)(0, ReadInt64(*map, "maxChunkSizeBytes", 0));
  cfg.probe_strategy = ReadString(*map, "probeStrategy", "rangeGet");
  cfg.chunk_max_retries = (std::max)(0, ReadInt(*map, "chunkMaxRetries", 3));
  cfg.retry_base_delay_ms =
      (std::max<int64_t>)(100, ReadInt64(*map, "retryBaseDelayMs", 500));
  cfg.retry_max_delay_ms = (std::max<int64_t>)(
      cfg.retry_base_delay_ms, ReadInt64(*map, "retryMaxDelayMs", 5000));
  cfg.fallback_to_single_stream =
      ReadBool(*map, "fallbackToSingleStream", true);
  cfg.validate_range_consistency =
      ReadBool(*map, "validateRangeConsistency", true);
  cfg.preallocate_file = ReadBool(*map, "preallocateFile", true);
  return cfg;
}

}  // namespace xue_hua_navite_background_downloader
