#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_CHUNK_RECORD_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_CHUNK_RECORD_H_

#include <flutter_linux/flutter_linux.h>

#include <cstdint>
#include <string>

/**
 * @brief 单个下载分片状态记录 / State record for an individual download chunk.
 */
struct ChunkRecord {
  int index = 0;
  int64_t start_byte = 0;
  int64_t end_byte = -1;
  int64_t downloaded_bytes = 0;
  std::string status = "pending";
  int retry_count = 0;

  /** @brief 返回分片总字节长度 / Returns total byte length of this chunk. */
  int64_t TotalBytes() const {
    return end_byte >= start_byte ? (end_byte - start_byte + 1) : 0;
  }

  /** @brief 返回分片是否已完成 / Returns whether this chunk is completed. */
  bool IsCompleted() const {
    const int64_t tot = TotalBytes();
    return status == "completed" || (tot > 0 && downloaded_bytes >= tot);
  }

  /** @brief 序列化为 FlValue 映射 / Serializes chunk into FlValue map. */
  FlValue* ToFlValue() const {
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
};


#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_CHUNK_RECORD_H_
