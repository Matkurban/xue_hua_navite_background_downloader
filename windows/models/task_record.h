#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_TASK_RECORD_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_TASK_RECORD_H_

#include <flutter/standard_method_codec.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "models/chunk_record.h"
#include "models/error_record.h"
#include "models/multipart_config_record.h"
#include "models/notification_config_record.h"

namespace xue_hua_navite_background_downloader {

/**
 * @brief 单个下载任务的完整内存与持久化状态记录 / Complete in-memory and persisted state record for a task.
 */
struct TaskRecord {
  std::string task_id;
  std::string url;
  std::string method = "GET";
  std::string post_body;
  std::string save_directory;
  std::string file_name;
  std::string save_path;
  std::string group = "default";
  std::string priority = "normal";
  std::string conflict_resolution = "overwrite";
  std::string status = "queued";
  int64_t downloaded_bytes = 0;
  int64_t total_bytes = -1;
  double progress = 0.0;
  double bytes_per_second = 0.0;
  int64_t estimated_remaining_ms = -1;
  int retry_count = 0;
  int max_retries = 3;
  bool supports_resume = true;
  bool allow_pause = true;
  bool requires_unmetered_network = false;
  std::string expected_checksum;
  std::string checksum_algorithm = "sha256";
  std::string computed_checksum;
  std::string mime_type;
  std::string etag;
  std::string last_modified;
  ErrorRecord error;
  int64_t created_at_ms = 0;
  int64_t updated_at_ms = 0;
  int64_t completed_at_ms = 0;
  bool has_completed_at = false;
  std::map<std::string, std::string> headers;
  std::map<std::string, std::string> metadata;
  NotificationConfigRecord notification_config;

  bool is_multipart = false;
  int chunk_count = 1;
  int active_chunk_count = 0;
  std::vector<ChunkRecord> chunks;

  bool has_multipart_override = false;
  MultipartConfigRecord multipart_config;
  int64_t max_bytes_per_second = 0;
  bool has_max_bytes_per_second = false;
  int64_t retry_base_delay_ms = 0;
  bool has_retry_base_delay_ms = false;
  int64_t expected_file_size = -1;
  bool has_expected_file_size = false;

  flutter::EncodableMap ToMap() const;
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_TASK_RECORD_H_
