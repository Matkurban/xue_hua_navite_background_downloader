#include "models/task_record.h"

namespace xue_hua_navite_background_downloader {

flutter::EncodableMap TaskRecord::ToMap() const {
  flutter::EncodableMap m;
  m[flutter::EncodableValue("taskId")] = flutter::EncodableValue(task_id);
  m[flutter::EncodableValue("url")] = flutter::EncodableValue(url);
  m[flutter::EncodableValue("saveDirectory")] =
      flutter::EncodableValue(save_directory);
  m[flutter::EncodableValue("fileName")] = flutter::EncodableValue(file_name);
  m[flutter::EncodableValue("savePath")] = flutter::EncodableValue(save_path);
  m[flutter::EncodableValue("status")] = flutter::EncodableValue(status);
  m[flutter::EncodableValue("group")] = flutter::EncodableValue(group);
  m[flutter::EncodableValue("priority")] = flutter::EncodableValue(priority);
  m[flutter::EncodableValue("conflictResolution")] =
      flutter::EncodableValue(conflict_resolution);
  m[flutter::EncodableValue("downloadedBytes")] =
      flutter::EncodableValue(downloaded_bytes);
  m[flutter::EncodableValue("totalBytes")] =
      flutter::EncodableValue(total_bytes);
  m[flutter::EncodableValue("progress")] = flutter::EncodableValue(progress);
  m[flutter::EncodableValue("bytesPerSecond")] =
      flutter::EncodableValue(bytes_per_second);
  m[flutter::EncodableValue("estimatedRemainingMs")] =
      flutter::EncodableValue(estimated_remaining_ms);
  m[flutter::EncodableValue("retryCount")] =
      flutter::EncodableValue(retry_count);
  m[flutter::EncodableValue("maxRetries")] =
      flutter::EncodableValue(max_retries);
  m[flutter::EncodableValue("supportsResume")] =
      flutter::EncodableValue(supports_resume);
  m[flutter::EncodableValue("requiresUnmeteredNetwork")] =
      flutter::EncodableValue(requires_unmetered_network);
  m[flutter::EncodableValue("expectedChecksum")] =
      expected_checksum.empty() ? flutter::EncodableValue()
                                : flutter::EncodableValue(expected_checksum);
  m[flutter::EncodableValue("checksumAlgorithm")] =
      flutter::EncodableValue(checksum_algorithm);
  m[flutter::EncodableValue("computedChecksum")] =
      computed_checksum.empty() ? flutter::EncodableValue()
                                : flutter::EncodableValue(computed_checksum);
  m[flutter::EncodableValue("mimeType")] =
      mime_type.empty() ? flutter::EncodableValue()
                        : flutter::EncodableValue(mime_type);
  m[flutter::EncodableValue("eTag")] =
      etag.empty() ? flutter::EncodableValue() : flutter::EncodableValue(etag);
  m[flutter::EncodableValue("error")] =
      error.has_error ? flutter::EncodableValue(error.ToMap())
                      : flutter::EncodableValue();
  m[flutter::EncodableValue("createdAtMs")] =
      flutter::EncodableValue(created_at_ms);
  m[flutter::EncodableValue("updatedAtMs")] =
      flutter::EncodableValue(updated_at_ms);
  m[flutter::EncodableValue("completedAtMs")] =
      completed_at_ms > 0 ? flutter::EncodableValue(completed_at_ms)
                          : flutter::EncodableValue();

  flutter::EncodableMap h_map;
  for (const auto& kv : headers) {
    h_map[flutter::EncodableValue(kv.first)] =
        flutter::EncodableValue(kv.second);
  }
  m[flutter::EncodableValue("headers")] = flutter::EncodableValue(h_map);

  flutter::EncodableMap meta_map;
  for (const auto& kv : metadata) {
    meta_map[flutter::EncodableValue(kv.first)] =
        flutter::EncodableValue(kv.second);
  }
  m[flutter::EncodableValue("metadata")] = flutter::EncodableValue(meta_map);
  m[flutter::EncodableValue("notificationConfig")] =
      flutter::EncodableValue(notification_config.ToMap());
  m[flutter::EncodableValue("isMultipart")] =
      flutter::EncodableValue(is_multipart);
  m[flutter::EncodableValue("chunkCount")] =
      flutter::EncodableValue(chunk_count);
  m[flutter::EncodableValue("activeChunkCount")] =
      flutter::EncodableValue(active_chunk_count);
  flutter::EncodableList chunk_list;
  for (const auto& c : chunks) {
    chunk_list.push_back(flutter::EncodableValue(c.ToMap()));
  }
  m[flutter::EncodableValue("chunks")] = flutter::EncodableValue(chunk_list);
  return m;
}

}  // namespace xue_hua_navite_background_downloader
