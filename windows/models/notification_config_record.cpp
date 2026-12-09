#include "models/notification_config_record.h"

namespace xue_hua_navite_background_downloader {

namespace {

bool ReadBool(const flutter::EncodableMap& map,
              const std::string& key,
              bool fallback) {
  auto it = map.find(flutter::EncodableValue(key));
  if (it != map.end() && std::holds_alternative<bool>(it->second)) {
    return std::get<bool>(it->second);
  }
  return fallback;
}

std::string ReadString(const flutter::EncodableMap& map,
                       const std::string& key,
                       const std::string& fallback) {
  auto it = map.find(flutter::EncodableValue(key));
  if (it != map.end() && std::holds_alternative<std::string>(it->second)) {
    return std::get<std::string>(it->second);
  }
  return fallback;
}

}  // namespace

flutter::EncodableMap NotificationConfigRecord::ToMap() const {
  flutter::EncodableMap m;
  m[flutter::EncodableValue("enabled")] = flutter::EncodableValue(enabled);
  m[flutter::EncodableValue("title")] =
      title.empty() ? flutter::EncodableValue() : flutter::EncodableValue(title);
  m[flutter::EncodableValue("runningBody")] =
      running_body.empty() ? flutter::EncodableValue()
                           : flutter::EncodableValue(running_body);
  m[flutter::EncodableValue("completedBody")] =
      completed_body.empty() ? flutter::EncodableValue()
                             : flutter::EncodableValue(completed_body);
  m[flutter::EncodableValue("failedBody")] =
      failed_body.empty() ? flutter::EncodableValue()
                          : flutter::EncodableValue(failed_body);
  m[flutter::EncodableValue("showProgress")] =
      flutter::EncodableValue(show_progress);
  return m;
}

NotificationConfigRecord NotificationConfigRecord::FromMap(
    const flutter::EncodableMap* map) {
  NotificationConfigRecord cfg;
  if (!map) return cfg;
  cfg.enabled = ReadBool(*map, "enabled", true);
  cfg.title = ReadString(*map, "title", "");
  cfg.running_body = ReadString(*map, "runningBody", "");
  cfg.completed_body = ReadString(*map, "completedBody", "");
  cfg.failed_body = ReadString(*map, "failedBody", "");
  cfg.show_progress = ReadBool(*map, "showProgress", true);
  return cfg;
}

}  // namespace xue_hua_navite_background_downloader
