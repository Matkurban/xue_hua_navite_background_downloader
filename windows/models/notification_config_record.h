#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_NOTIFICATION_CONFIG_RECORD_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_NOTIFICATION_CONFIG_RECORD_H_

#include <flutter/standard_method_codec.h>

#include <string>

namespace xue_hua_navite_background_downloader {

/**
 * @brief 单任务系统通知配置记录 / Per-task system notification configuration record.
 */
struct NotificationConfigRecord {
  bool enabled = true;
  std::string title;
  std::string running_body;
  std::string completed_body;
  std::string failed_body;
  bool show_progress = true;

  flutter::EncodableMap ToMap() const;
  static NotificationConfigRecord FromMap(const flutter::EncodableMap* map);
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_NOTIFICATION_CONFIG_RECORD_H_
