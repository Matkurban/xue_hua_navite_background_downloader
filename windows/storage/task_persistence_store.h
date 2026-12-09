#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_STORAGE_TASK_PERSISTENCE_STORE_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_STORAGE_TASK_PERSISTENCE_STORE_H_

#include <map>
#include <string>
#include <vector>

#include "models/task_record.h"

namespace xue_hua_navite_background_downloader {

/**
 * @brief Windows 任务列表 JSON 持久化与旧 TSV 兼容迁移存储 / JSON persistence store with legacy TSV migration.
 */
class TaskPersistenceStore {
 public:
  /**
   * @brief 原子写入完整任务列表 JSON 文件 / Atomically persists all task records to JSON.
   */
  static bool SaveTasks(const std::string& json_path,
                        const std::map<std::string, TaskRecord>& tasks);

  /**
   * @brief 读取持久化任务列表（支持自动从旧版 TSV 迁移） / Loads persisted tasks with legacy TSV fallback.
   */
  static std::vector<TaskRecord> LoadTasks(const std::string& json_path,
                                           const std::string& legacy_tsv_path);
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_STORAGE_TASK_PERSISTENCE_STORE_H_
