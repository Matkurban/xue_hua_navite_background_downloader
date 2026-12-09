#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLATFORM_PENDING_NOTIFICATION_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLATFORM_PENDING_NOTIFICATION_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>

namespace xue_hua_navite_background_downloader {

/**
 * @brief 待在平台线程投递的 Windows 托盘气球通知负载 / Pending Windows tray balloon notification payload.
 */
struct PendingNotification {
  std::wstring title;
  std::wstring body;
  DWORD info_flags = 0;
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLATFORM_PENDING_NOTIFICATION_H_
