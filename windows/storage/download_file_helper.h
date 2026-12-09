#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_STORAGE_DOWNLOAD_FILE_HELPER_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_STORAGE_DOWNLOAD_FILE_HELPER_H_

#include <cstdint>
#include <filesystem>
#include <set>
#include <string>

namespace xue_hua_navite_background_downloader {

/**
 * @brief 文件名清洗、冲突路径解析、无异常数值解析与 If-Range 选择辅助类。
 *
 * File sanitization, conflict-safe path resolution, exception-free numeric parsing,
 * and RFC 9110 If-Range validator selection helpers.
 */
class DownloadFileHelper {
 public:
  static std::string ToLowerAscii(const std::string& input);
  static std::string NormalizePathKey(const std::filesystem::path& path);
  static std::string SanitizeFileName(const std::string& name, int64_t now_ms);
  static std::string InferFileNameFromUrl(const std::string& url,
                                          int64_t now_ms);
  static std::filesystem::path SafeChildPath(const std::filesystem::path& dir,
                                             const std::string& file_name,
                                             int64_t now_ms);
  static std::filesystem::path ResolveDestinationPath(
      const std::filesystem::path& dir,
      const std::string& file_name,
      const std::string& conflict_resolution,
      const std::set<std::string>& reserved_paths,
      int64_t now_ms);
  static std::string SelectIfRangeValidator(const std::string& etag,
                                            const std::string& last_modified);
  static bool TryParseInt64(const std::string& text, int64_t* out);
  static bool TryParseInt(const std::string& text, int* out);
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_STORAGE_DOWNLOAD_FILE_HELPER_H_
