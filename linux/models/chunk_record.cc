#include "models/chunk_record.h"

namespace xue_hua_linux_downloader {

int64_t ChunkRecord::TotalBytes() const {
  return end_byte >= start_byte ? (end_byte - start_byte + 1) : 0;
}

bool ChunkRecord::IsCompleted() const {
  const int64_t tot = TotalBytes();
  return status == "completed" || (tot > 0 && downloaded_bytes >= tot);
}

FlValue* ChunkRecord::ToFlValue() const {
  FlValue* m = fl_value_new_map();
  fl_value_set_string_take(m, "index", fl_value_new_int(index));
  fl_value_set_string_take(m, "startByte", fl_value_new_int(start_byte));
  fl_value_set_string_take(m, "endByte", fl_value_new_int(end_byte));
  fl_value_set_string_take(m, "downloadedBytes",
                           fl_value_new_int(downloaded_bytes));
  fl_value_set_string_take(m, "status", fl_value_new_string(status.c_str()));
  fl_value_set_string_take(m, "retryCount", fl_value_new_int(retry_count));
  return m;
}

}  // namespace xue_hua_linux_downloader
