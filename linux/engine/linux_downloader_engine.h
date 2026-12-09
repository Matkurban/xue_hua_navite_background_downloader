#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_ENGINE_LINUX_DOWNLOADER_ENGINE_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_ENGINE_LINUX_DOWNLOADER_ENGINE_H_

#include <flutter_linux/flutter_linux.h>

#include "include/xue_hua_navite_background_downloader/xue_hua_navite_background_downloader_plugin.h"

void xue_hua_engine_attach_plugin(
    XueHuaNaviteBackgroundDownloaderPlugin* plugin);
void xue_hua_engine_detach_plugin(
    XueHuaNaviteBackgroundDownloaderPlugin* plugin);
FlMethodResponse* xue_hua_engine_handle_call(const gchar* method,
                                             FlValue* args);

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_ENGINE_LINUX_DOWNLOADER_ENGINE_H_
