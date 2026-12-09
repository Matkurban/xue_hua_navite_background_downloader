#include "models/multipart_config_record.h"

#include <algorithm>

namespace xue_hua_linux_downloader {

namespace {

std::string ReadFlString(FlValue* map, const char* key,
                         const std::string& def) {
  if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return def;
  FlValue* v = fl_value_lookup_string(map, key);
  if (!v || fl_value_get_type(v) != FL_VALUE_TYPE_STRING) return def;
  const gchar* s = fl_value_get_string(v);
  return s ? std::string(s) : def;
}

int64_t ReadFlInt(FlValue* map, const char* key, int64_t def) {
  if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return def;
  FlValue* v = fl_value_lookup_string(map, key);
  if (!v) return def;
  if (fl_value_get_type(v) == FL_VALUE_TYPE_INT) return fl_value_get_int(v);
  if (fl_value_get_type(v) == FL_VALUE_TYPE_FLOAT) {
    return static_cast<int64_t>(fl_value_get_float(v));
  }
  return def;
}

bool ReadFlBool(FlValue* map, const char* key, bool def) {
  if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return def;
  FlValue* v = fl_value_lookup_string(map, key);
  if (!v || fl_value_get_type(v) != FL_VALUE_TYPE_BOOL) return def;
  return fl_value_get_bool(v);
}

}  // namespace

MultipartConfigRecord MultipartConfigRecord::FromFlValue(FlValue* map) {
  MultipartConfigRecord cfg;
  if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return cfg;
  cfg.enabled = ReadFlBool(map, "enabled", true);
  cfg.threads_per_task = std::clamp<int>(
      static_cast<int>(ReadFlInt(map, "threadsPerTask", 3)), 1, 16);
  cfg.min_file_size_bytes = std::max<int64_t>(
      0, ReadFlInt(map, "minFileSizeBytes", 2LL * 1024LL * 1024LL));
  cfg.min_chunk_size_bytes =
      std::max<int64_t>(1, ReadFlInt(map, "minChunkSizeBytes", 512LL * 1024LL));
  cfg.max_chunk_size_bytes =
      std::max<int64_t>(0, ReadFlInt(map, "maxChunkSizeBytes", 0));
  cfg.probe_strategy = ReadFlString(map, "probeStrategy", "rangeGet");
  cfg.chunk_max_retries =
      std::max<int>(0, static_cast<int>(ReadFlInt(map, "chunkMaxRetries", 3)));
  cfg.retry_base_delay_ms =
      std::max<int64_t>(100, ReadFlInt(map, "retryBaseDelayMs", 500));
  cfg.retry_max_delay_ms = std::max<int64_t>(
      cfg.retry_base_delay_ms, ReadFlInt(map, "retryMaxDelayMs", 5000));
  cfg.fallback_to_single_stream =
      ReadFlBool(map, "fallbackToSingleStream", true);
  cfg.validate_range_consistency =
      ReadFlBool(map, "validateRangeConsistency", true);
  cfg.preallocate_file = ReadFlBool(map, "preallocateFile", true);
  return cfg;
}

}  // namespace xue_hua_linux_downloader
