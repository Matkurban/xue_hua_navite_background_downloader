#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_SIDECAR_METADATA_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_SIDECAR_METADATA_H_

#include <cstdint>
#include <string>
#include <vector>

#include "models/chunk_record.h"

namespace xue_hua_linux_downloader {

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
  bool IsValidFor(const std::string& expected_url) const;
};

}  // namespace xue_hua_linux_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_SIDECAR_METADATA_H_
