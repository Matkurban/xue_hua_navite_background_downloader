#include "models/error_record.h"

namespace xue_hua_navite_background_downloader {

flutter::EncodableMap ErrorRecord::ToMap() const {
  flutter::EncodableMap m;
  m[flutter::EncodableValue("code")] = flutter::EncodableValue(code);
  m[flutter::EncodableValue("message")] = flutter::EncodableValue(message);
  if (has_http_status) {
    m[flutter::EncodableValue("httpStatusCode")] =
        flutter::EncodableValue(http_status_code);
  } else {
    m[flutter::EncodableValue("httpStatusCode")] = flutter::EncodableValue();
  }
  m[flutter::EncodableValue("isRecoverable")] =
      flutter::EncodableValue(is_recoverable);
  return m;
}

}  // namespace xue_hua_navite_background_downloader
