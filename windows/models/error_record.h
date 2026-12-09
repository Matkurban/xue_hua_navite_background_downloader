#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_ERROR_RECORD_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_ERROR_RECORD_H_

#include <flutter/standard_method_codec.h>

#include <string>

namespace xue_hua_navite_background_downloader {

/**
 * @brief 任务失败错误详情记录 / Structured failure details for a download task.
 */
struct ErrorRecord {
  bool has_error = false;
  std::string code;
  std::string message;
  int http_status_code = 0;
  bool has_http_status = false;
  bool is_recoverable = true;

  flutter::EncodableMap ToMap() const;
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_MODELS_ERROR_RECORD_H_
