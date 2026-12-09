#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_STORAGE_TASK_PERSISTENCE_STORE_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_STORAGE_TASK_PERSISTENCE_STORE_H_

#include <filesystem>
#include <map>
#include <string>

#include "models/linux_task_record.h"

namespace xue_hua_linux_downloader {

/**
 * @brief Linux 任务全量 JSON 持久化存储与旧版 TSV 自动迁移器。
 *
 * Full-fidelity JSON task persistence store with atomic replace and legacy TSV migration.
 */
class TaskPersistenceStore {
 public:
  /** @brief 原子写入全部任务到 JSON 文件 / Atomically saves all tasks to a JSON file. */
  static bool SaveTasks(const std::filesystem::path& json_path,
                        const std::map<std::string, LinuxTaskRecord>& tasks);

  /** @brief 从 JSON 加载任务，若不存在则自动从旧版 TSV 迁移 / Loads tasks from JSON or migrates legacy TSV. */
  static bool LoadTasks(const std::filesystem::path& json_path,
                        const std::filesystem::path& legacy_tsv_path,
                        std::map<std::string, LinuxTaskRecord>* out_tasks,
                        bool* out_migrated_from_legacy);
};

}  // namespace xue_hua_linux_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_STORAGE_TASK_PERSISTENCE_STORE_H_
