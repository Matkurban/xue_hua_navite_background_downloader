#include "models/chunk_record.h"

namespace xue_hua_navite_background_downloader {

flutter::EncodableMap ChunkRecord::ToMap() const {
  flutter::EncodableMap m;
  m[flutter::EncodableValue("index")] = flutter::EncodableValue(index);
  m[flutter::EncodableValue("startByte")] = flutter::EncodableValue(start_byte);
  m[flutter::EncodableValue("endByte")] = flutter::EncodableValue(end_byte);
  m[flutter::EncodableValue("downloadedBytes")] =
      flutter::EncodableValue(downloaded_bytes);
  m[flutter::EncodableValue("status")] = flutter::EncodableValue(status);
  m[flutter::EncodableValue("retryCount")] =
      flutter::EncodableValue(retry_count);
  return m;
}

}  // namespace xue_hua_navite_background_downloader
