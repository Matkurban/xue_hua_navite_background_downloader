#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_CHUNK_RECORD_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_CHUNK_RECORD_H_

#include <flutter/standard_method_codec.h>

#include <cstdint>
#include <string>

namespace xue_hua_navite_background_downloader {

/**
 * @brief 单个下载分片的状态记录 / State record for an individual download chunk.
 */
struct ChunkRecord {
  int index = 0;
  int64_t start_byte = 0;
  int64_t end_byte = -1;
  int64_t downloaded_bytes = 0;
  std::string status = "pending";
  int retry_count = 0;

  int64_t TotalBytes() const {
    return end_byte >= start_byte ? (end_byte - start_byte + 1) : 0;
  }

  bool IsCompleted() const {
    const int64_t total = TotalBytes();
    return status == "completed" || (total > 0 && downloaded_bytes >= total);
  }

  flutter::EncodableMap ToMap() const;
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_CHUNK_RECORD_H_
