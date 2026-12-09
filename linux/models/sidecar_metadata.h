#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_SIDECAR_METADATA_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_SIDECAR_METADATA_H_

#include <cstdint>
#include <string>
#include <vector>

#include "models/chunk_record.h"

/**
 * @brief `.part.meta` Sidecar 分片元数据持久化结构 / Sidecar metadata persisted in `.part.meta`.
 */
struct SidecarMetadata {
  int version = 1;
  std::string url;
  int64_t total_bytes = -1;
  std::string etag;
  std::string last_modified;
  std::vector<ChunkRecord> chunks;

  /** @brief 校验 URL 与分片连续覆盖 `[0, total_bytes - 1]` / Validates URL and contiguous ranges. */
  bool IsValidFor(const std::string& expected_url) const {
    if (url != expected_url || total_bytes <= 0 || chunks.empty()) return false;
    int64_t expected_start = 0;
    int expected_index = 0;
    for (const auto& c : chunks) {
      if (c.index != expected_index) {
        return false;
      }
      ++expected_index;
      if (c.start_byte != expected_start || c.end_byte < c.start_byte) {
        return false;
      }
      if (c.downloaded_bytes < 0 || c.downloaded_bytes > c.TotalBytes()) {
        return false;
      }
      expected_start = c.end_byte + 1;
    }
    return expected_start == total_bytes;
  }
};


#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_SIDECAR_METADATA_H_
