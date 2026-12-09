#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN_PRIVATE_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN_PRIVATE_H_

#include <flutter_linux/flutter_linux.h>

#include "include/xue_hua_navite_background_downloader/xue_hua_navite_background_downloader_plugin.h"

// This file exposes some plugin internals for unit testing and engine bridging.
FlMethodResponse* get_capabilities_response();
void xue_hua_plugin_emit_event(XueHuaNaviteBackgroundDownloaderPlugin* plugin,
                               FlValue* value);

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN_PRIVATE_H_
