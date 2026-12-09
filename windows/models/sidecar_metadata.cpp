#include "models/sidecar_metadata.h"

namespace xue_hua_navite_background_downloader {

bool SidecarMetadata::IsValidFor(const std::string& expected_url) const {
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

}  // namespace xue_hua_navite_background_downloader
