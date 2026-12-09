#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_CHUNK_RECORD_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_CHUNK_RECORD_H_

#include <flutter_linux/flutter_linux.h>

#include <cstdint>
#include <string>

namespace xue_hua_linux_downloader {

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
  int64_t TotalBytes() const;

  /** @brief 返回分片是否已完成 / Returns whether this chunk is completed. */
  bool IsCompleted() const;

  /** @brief 序列化为 FlValue 映射 / Serializes chunk into FlValue map. */
  FlValue* ToFlValue() const;
};

}  // namespace xue_hua_linux_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_CHUNK_RECORD_H_
