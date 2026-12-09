#include "models/linux_task_record.h"

namespace xue_hua_linux_downloader {

FlValue* LinuxTaskRecord::ToFlValue() const {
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
      etag.empty() ? fl_value_new_null() : fl_value_new_string(etag.c_str()));
  fl_value_set_string_take(
      m, "mimeType",
      mime_type.empty() ? fl_value_new_null()
                        : fl_value_new_string(mime_type.c_str()));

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

  fl_value_set_string_take(m, "createdAtMs", fl_value_new_int(created_at_ms));
  fl_value_set_string_take(m, "updatedAtMs", fl_value_new_int(updated_at_ms));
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
  fl_value_set_string_take(
      n_map, "runningBody",
      notify_running_body.empty()
          ? fl_value_new_null()
          : fl_value_new_string(notify_running_body.c_str()));
  fl_value_set_string_take(
      n_map, "completedBody",
      notify_completed_body.empty()
          ? fl_value_new_null()
          : fl_value_new_string(notify_completed_body.c_str()));
  fl_value_set_string_take(
      n_map, "failedBody",
      notify_failed_body.empty()
          ? fl_value_new_null()
          : fl_value_new_string(notify_failed_body.c_str()));
  fl_value_set_string_take(n_map, "showProgress",
                           fl_value_new_bool(notify_show_progress));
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

}  // namespace xue_hua_linux_downloader
