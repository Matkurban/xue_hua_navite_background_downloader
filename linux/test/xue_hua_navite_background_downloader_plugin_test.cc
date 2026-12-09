#include <flutter_linux/flutter_linux.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstring>

#include "include/xue_hua_navite_background_downloader/xue_hua_navite_background_downloader_plugin.h"
#include "xue_hua_navite_background_downloader_plugin_private.h"

namespace xue_hua_navite_background_downloader {
namespace test {

TEST(XueHuaNaviteBackgroundDownloaderPlugin, GetCapabilities) {
  g_autoptr(FlMethodResponse) response = get_capabilities_response();
  ASSERT_NE(response, nullptr);
  ASSERT_TRUE(FL_IS_METHOD_SUCCESS_RESPONSE(response));
  FlValue* result =
      fl_method_success_response_get_result(FL_METHOD_SUCCESS_RESPONSE(response));
  ASSERT_EQ(fl_value_get_type(result), FL_VALUE_TYPE_MAP);
  FlValue* platform = fl_value_lookup_string(result, "platform");
  ASSERT_NE(platform, nullptr);
  EXPECT_STREQ(fl_value_get_string(platform), "linux");
  FlValue* store = fl_value_lookup_string(result, "taskStorePath");
  ASSERT_NE(store, nullptr);
  ASSERT_EQ(fl_value_get_type(store), FL_VALUE_TYPE_STRING);
  const gchar* store_path = fl_value_get_string(store);
  ASSERT_NE(store_path, nullptr);
  EXPECT_NE(std::strstr(store_path, "xue_hua_downloader_tasks.json"), nullptr);

  FlValue* mp = fl_value_lookup_string(result, "supportsMultipartDownload");
  ASSERT_NE(mp, nullptr);
  ASSERT_EQ(fl_value_get_type(mp), FL_VALUE_TYPE_BOOL);
  FlValue* max_threads = fl_value_lookup_string(result, "maxThreadsPerTask");
  ASSERT_NE(max_threads, nullptr);
  ASSERT_EQ(fl_value_get_type(max_threads), FL_VALUE_TYPE_INT);
  FlValue* throttle =
      fl_value_lookup_string(result, "supportsBandwidthThrottling");
  ASSERT_NE(throttle, nullptr);
  ASSERT_EQ(fl_value_get_type(throttle), FL_VALUE_TYPE_BOOL);
#if defined(HAVE_LIBCURL)
  EXPECT_TRUE(fl_value_get_bool(mp));
  EXPECT_EQ(fl_value_get_int(max_threads), 16);
  EXPECT_TRUE(fl_value_get_bool(throttle));
#else
  EXPECT_FALSE(fl_value_get_bool(mp));
  EXPECT_EQ(fl_value_get_int(max_threads), 1);
  EXPECT_FALSE(fl_value_get_bool(throttle));
#endif
}

}  // namespace test
}  // namespace xue_hua_navite_background_downloader
