#include "include/xue_hua_navite_background_downloader/xue_hua_navite_background_downloader_plugin.h"

#include <flutter_linux/flutter_linux.h>
#include <gtk/gtk.h>

#include "engine/linux_downloader_engine.h"
#include "xue_hua_navite_background_downloader_plugin_private.h"

#define XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN(obj) \
  (G_TYPE_CHECK_INSTANCE_CAST(                           \
      (obj), xue_hua_navite_background_downloader_plugin_get_type(), \
      XueHuaNaviteBackgroundDownloaderPlugin))

struct _XueHuaNaviteBackgroundDownloaderPlugin {
  GObject parent_instance;
  FlEventChannel* event_channel;
  bool event_listening;
};

G_DEFINE_TYPE(XueHuaNaviteBackgroundDownloaderPlugin,
              xue_hua_navite_background_downloader_plugin,
              g_object_get_type())

void xue_hua_plugin_emit_event(XueHuaNaviteBackgroundDownloaderPlugin* plugin,
                               FlValue* value) {
  if (plugin && plugin->event_channel && plugin->event_listening) {
    fl_event_channel_send(plugin->event_channel, value, nullptr, nullptr);
  }
}

static void xue_hua_navite_background_downloader_plugin_handle_method_call(
    XueHuaNaviteBackgroundDownloaderPlugin* /*self*/,
    FlMethodCall* method_call) {
  const gchar* method = fl_method_call_get_name(method_call);
  FlValue* args = fl_method_call_get_args(method_call);
  g_autoptr(FlMethodResponse) response =
      xue_hua_engine_handle_call(method, args);
  fl_method_call_respond(method_call, response, nullptr);
}

static void xue_hua_navite_background_downloader_plugin_dispose(
    GObject* object) {
  XueHuaNaviteBackgroundDownloaderPlugin* self =
      XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN(object);
  xue_hua_engine_detach_plugin(self);
  if (self->event_channel) {
    g_object_remove_weak_pointer(
        G_OBJECT(self->event_channel),
        reinterpret_cast<gpointer*>(&self->event_channel));
    self->event_channel = nullptr;
  }
  self->event_listening = false;
  G_OBJECT_CLASS(xue_hua_navite_background_downloader_plugin_parent_class)
      ->dispose(object);
}

static void xue_hua_navite_background_downloader_plugin_class_init(
    XueHuaNaviteBackgroundDownloaderPluginClass* klass) {
  G_OBJECT_CLASS(klass)->dispose =
      xue_hua_navite_background_downloader_plugin_dispose;
}

static void xue_hua_navite_background_downloader_plugin_init(
    XueHuaNaviteBackgroundDownloaderPlugin* self) {
  self->event_channel = nullptr;
  self->event_listening = false;
}

static void method_call_cb(FlMethodChannel* /*channel*/,
                           FlMethodCall* method_call, gpointer user_data) {
  XueHuaNaviteBackgroundDownloaderPlugin* plugin =
      XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN(user_data);
  xue_hua_navite_background_downloader_plugin_handle_method_call(plugin,
                                                                 method_call);
}

static FlMethodErrorResponse* event_listen_cb(FlEventChannel* /*channel*/,
                                              FlValue* /*args*/,
                                              gpointer user_data) {
  XueHuaNaviteBackgroundDownloaderPlugin* plugin =
      XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN(user_data);
  plugin->event_listening = true;
  return nullptr;
}

static FlMethodErrorResponse* event_cancel_cb(FlEventChannel* /*channel*/,
                                              FlValue* /*args*/,
                                              gpointer user_data) {
  XueHuaNaviteBackgroundDownloaderPlugin* plugin =
      XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN(user_data);
  plugin->event_listening = false;
  return nullptr;
}

/**
 * @brief 向 Flutter Linux 注册器注册方法通道与事件通道 / Registers method and event channels with FlPluginRegistrar.
 * @param registrar Flutter Linux 插件注册器 / Plugin registrar.
 */
void xue_hua_navite_background_downloader_plugin_register_with_registrar(
    FlPluginRegistrar* registrar) {
  XueHuaNaviteBackgroundDownloaderPlugin* plugin =
      XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN(g_object_new(
          xue_hua_navite_background_downloader_plugin_get_type(), nullptr));

  g_autoptr(FlStandardMethodCodec) codec = fl_standard_method_codec_new();
  g_autoptr(FlMethodChannel) method_channel = fl_method_channel_new(
      fl_plugin_registrar_get_messenger(registrar),
      "com.kurban.xue_hua_navite_background_downloader/methods",
      FL_METHOD_CODEC(codec));
  fl_method_channel_set_method_call_handler(
      method_channel, method_call_cb, g_object_ref(plugin), g_object_unref);

  g_autoptr(FlEventChannel) event_channel = fl_event_channel_new(
      fl_plugin_registrar_get_messenger(registrar),
      "com.kurban.xue_hua_navite_background_downloader/events",
      FL_METHOD_CODEC(codec));
  plugin->event_channel = event_channel;
  g_object_add_weak_pointer(G_OBJECT(event_channel),
                            reinterpret_cast<gpointer*>(&plugin->event_channel));
  fl_event_channel_set_stream_handlers(event_channel, event_listen_cb,
                                       event_cancel_cb, g_object_ref(plugin),
                                       g_object_unref);

  xue_hua_engine_attach_plugin(plugin);
  g_object_unref(plugin);
}
