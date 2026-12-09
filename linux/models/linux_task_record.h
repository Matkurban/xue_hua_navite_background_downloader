#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_LINUX_TASK_RECORD_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_LINUX_TASK_RECORD_H_

#include <flutter_linux/flutter_linux.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "models/chunk_record.h"
#include "models/multipart_config_record.h"

namespace xue_hua_linux_downloader {

/**
 * @brief Linux 平台完整下载任务记录 / Full Linux download task record.
 */
struct LinuxTaskRecord {
  std::string task_id;
  std::string url;
  std::string save_directory;
  std::string file_name;
  std::string save_path;
  std::string status = "queued";
  std::string group = "default";
  std::string priority = "normal";
  std::string conflict_resolution = "overwrite";
  std::string method = "GET";
  std::string post_body;
  int64_t downloaded_bytes = 0;
  int64_t total_bytes = -1;
  double progress = 0.0;
  double bytes_per_second = 0.0;
  int64_t estimated_remaining_ms = -1;
  int retry_count = 0;
  int max_retries = 2;
  bool supports_resume = true;
  bool allow_pause = true;
  bool requires_unmetered_network = false;
  std::string expected_checksum;
  std::string checksum_algorithm = "sha256";
  std::string computed_checksum;
  std::string etag;
  std::string last_modified;
  std::string mime_type;
  std::string error_code;
  std::string error_message;
  int http_status_code = 0;
  bool error_recoverable = true;
  int64_t created_at_ms = 0;
  int64_t updated_at_ms = 0;
  int64_t completed_at_ms = 0;
  std::map<std::string, std::string> headers;
  std::map<std::string, std::string> metadata;
  bool notify_enabled = true;
  std::string notify_title;
  std::string notify_running_body;
  std::string notify_completed_body;
  std::string notify_failed_body;
  bool notify_show_progress = true;
  bool has_multipart_override = false;
  MultipartConfigRecord multipart_config;
  bool has_max_bytes_per_second = false;
  int64_t max_bytes_per_second = 0;
  bool has_retry_base_delay_ms = false;
  int64_t retry_base_delay_ms = 500;
  bool has_expected_file_size = false;
  int64_t expected_file_size = -1;
  bool is_multipart = false;
  int chunk_count = 1;
  int active_chunk_count = 0;
  std::vector<ChunkRecord> chunks;

  /** @brief 序列化为平台通道 FlValue 映射 / Serializes task snapshot to FlValue map. */
  FlValue* ToFlValue() const;
};

}  // namespace xue_hua_linux_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_LINUX_TASK_RECORD_H_
