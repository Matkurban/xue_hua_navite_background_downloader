#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_LINUX_TASK_RECORD_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_LINUX_TASK_RECORD_H_

#include <flutter_linux/flutter_linux.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "models/chunk_record.h"
#include "models/multipart_config_record.h"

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
  FlValue* ToFlValue() const {
    FlValue* m = fl_value_new_map();
    fl_value_set_string_take(m, "taskId", fl_value_new_string(task_id.c_str()));
    fl_value_set_string_take(m, "url", fl_value_new_string(url.c_str()));
    fl_value_set_string_take(m, "saveDirectory",
                             fl_value_new_string(save_directory.c_str()));
    fl_value_set_string_take(m, "fileName",
                             fl_value_new_string(file_name.c_str()));
    fl_value_set_string_take(m, "savePath",
                             fl_value_new_string(save_path.c_str()));
    fl_value_set_string_take(m, "status", fl_value_new_string(status.c_str()));
    fl_value_set_string_take(m, "group", fl_value_new_string(group.c_str()));
    fl_value_set_string_take(m, "priority",
                             fl_value_new_string(priority.c_str()));
    fl_value_set_string_take(m, "conflictResolution",
                             fl_value_new_string(conflict_resolution.c_str()));
    fl_value_set_string_take(m, "downloadedBytes",
                             fl_value_new_int(downloaded_bytes));
    fl_value_set_string_take(m, "totalBytes", fl_value_new_int(total_bytes));
    fl_value_set_string_take(m, "progress", fl_value_new_float(progress));
    fl_value_set_string_take(m, "bytesPerSecond",
                             fl_value_new_float(bytes_per_second));
    fl_value_set_string_take(m, "estimatedRemainingMs",
                             fl_value_new_int(estimated_remaining_ms));
    fl_value_set_string_take(m, "retryCount", fl_value_new_int(retry_count));
    fl_value_set_string_take(m, "maxRetries", fl_value_new_int(max_retries));
    fl_value_set_string_take(m, "supportsResume",
                             fl_value_new_bool(supports_resume));
    fl_value_set_string_take(m, "requiresUnmeteredNetwork",
                             fl_value_new_bool(requires_unmetered_network));
    fl_value_set_string_take(
        m, "expectedChecksum",
        expected_checksum.empty()
            ? fl_value_new_null()
            : fl_value_new_string(expected_checksum.c_str()));
    fl_value_set_string_take(m, "checksumAlgorithm",
                             fl_value_new_string(checksum_algorithm.c_str()));
    fl_value_set_string_take(
        m, "computedChecksum",
        computed_checksum.empty()
            ? fl_value_new_null()
            : fl_value_new_string(computed_checksum.c_str()));
    fl_value_set_string_take(
        m, "eTag",
        etag.empty() ? fl_value_new_null()
                     : fl_value_new_string(etag.c_str()));

    if (!error_code.empty()) {
      FlValue* err = fl_value_new_map();
      fl_value_set_string_take(err, "code",
                               fl_value_new_string(error_code.c_str()));
      fl_value_set_string_take(err, "message",
                               fl_value_new_string(error_message.c_str()));
      if (http_status_code > 0) {
        fl_value_set_string_take(err, "httpStatusCode",
                                 fl_value_new_int(http_status_code));
      } else {
        fl_value_set_string_take(err, "httpStatusCode", fl_value_new_null());
      }
      fl_value_set_string_take(err, "isRecoverable",
                               fl_value_new_bool(error_recoverable));
      fl_value_set_string_take(m, "error", err);
    } else {
      fl_value_set_string_take(m, "error", fl_value_new_null());
    }

    fl_value_set_string_take(m, "createdAtMs",
                             fl_value_new_int(created_at_ms));
    fl_value_set_string_take(m, "updatedAtMs",
                             fl_value_new_int(updated_at_ms));
    fl_value_set_string_take(
        m, "completedAtMs",
        completed_at_ms > 0 ? fl_value_new_int(completed_at_ms)
                            : fl_value_new_null());

    FlValue* h_map = fl_value_new_map();
    for (const auto& kv : headers) {
      fl_value_set_string_take(h_map, kv.first.c_str(),
                               fl_value_new_string(kv.second.c_str()));
    }
    fl_value_set_string_take(m, "headers", h_map);

    FlValue* meta_map = fl_value_new_map();
    for (const auto& kv : metadata) {
      fl_value_set_string_take(meta_map, kv.first.c_str(),
                               fl_value_new_string(kv.second.c_str()));
    }
    fl_value_set_string_take(m, "metadata", meta_map);

    FlValue* n_map = fl_value_new_map();
    fl_value_set_string_take(n_map, "enabled",
                             fl_value_new_bool(notify_enabled));
    fl_value_set_string_take(
        n_map, "title",
        notify_title.empty() ? fl_value_new_null()
                             : fl_value_new_string(notify_title.c_str()));
    fl_value_set_string_take(n_map, "showProgress", fl_value_new_bool(true));
    fl_value_set_string_take(m, "notificationConfig", n_map);

    fl_value_set_string_take(m, "isMultipart", fl_value_new_bool(is_multipart));
    fl_value_set_string_take(m, "chunkCount", fl_value_new_int(chunk_count));
    fl_value_set_string_take(m, "activeChunkCount",
                             fl_value_new_int(active_chunk_count));
    FlValue* chunk_list = fl_value_new_list();
    for (const auto& c : chunks) {
      fl_value_append_take(chunk_list, c.ToFlValue());
    }
    fl_value_set_string_take(m, "chunks", chunk_list);
    return m;
  }
};

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_LINUX_TASK_RECORD_H_
