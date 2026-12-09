#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "xue_hua_navite_background_downloader_plugin.h"

#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace fs = std::filesystem;

namespace xue_hua_navite_background_downloader {

namespace {

constexpr wchar_t kEventWindowClassName[] =
    L"XueHuaNaviteBackgroundDownloaderEventWindow";
constexpr UINT kEventFlushMessage = WM_APP + 0x4855;
constexpr UINT kNotificationFlushMessage = WM_APP + 0x4856;
constexpr UINT_PTR kTrayCleanupTimerId = 1;
constexpr UINT kTrayCleanupDelayMs = 10000;

/**
 * @brief 返回当前毫秒级 Unix 时间戳 / Returns current Unix epoch timestamp in milliseconds.
 * @return 毫秒时间戳 / Epoch timestamp in ms.
 */
int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch())
      .count();
}

/**
 * @brief 将 UTF-8 字符串转换为 UTF-16 宽字符串 / Converts UTF-8 std::string to UTF-16 std::wstring.
 * @param str 源 UTF-8 字符串 / Source UTF-8 string.
 * @return 宽字符串 / Converted UTF-16 wstring.
 */
std::wstring Utf8ToWide(const std::string& str) {
  if (str.empty()) return std::wstring();
  int size_needed = MultiByteToWideChar(
      CP_UTF8, 0, str.data(), static_cast<int>(str.size()), nullptr, 0);
  if (size_needed <= 0) return std::wstring();
  std::wstring result(size_needed, 0);
  MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()),
                      &result[0], size_needed);
  return result;
}

/**
 * @brief 将 UTF-16 宽字符串转换为 UTF-8 字符串 / Converts UTF-16 std::wstring to UTF-8 std::string.
 * @param wstr 源宽字符串 / Source UTF-16 wstring.
 * @return UTF-8 字符串 / Converted UTF-8 string.
 */
std::string WideToUtf8(const std::wstring& wstr) {
  if (wstr.empty()) return std::string();
  int size_needed = WideCharToMultiByte(
      CP_UTF8, 0, wstr.data(), static_cast<int>(wstr.size()), nullptr, 0,
      nullptr, nullptr);
  if (size_needed <= 0) return std::string();
  std::string result(size_needed, 0);
  WideCharToMultiByte(CP_UTF8, 0, wstr.data(), static_cast<int>(wstr.size()),
                      &result[0], size_needed, nullptr, nullptr);
  return result;
}

/**
 * @brief 从 EncodableMap 读取字符串参数 / Reads a string argument from EncodableMap.
 */
std::string GetStringArg(const flutter::EncodableMap& map,
                         const std::string& key,
                         const std::string& fallback = "") {
  auto it = map.find(flutter::EncodableValue(key));
  if (it != map.end() && std::holds_alternative<std::string>(it->second)) {
    return std::get<std::string>(it->second);
  }
  return fallback;
}

/**
 * @brief 从 EncodableMap 读取布尔参数 / Reads a bool argument from EncodableMap.
 */
bool GetBoolArg(const flutter::EncodableMap& map,
                const std::string& key,
                bool fallback = false) {
  auto it = map.find(flutter::EncodableValue(key));
  if (it != map.end() && std::holds_alternative<bool>(it->second)) {
    return std::get<bool>(it->second);
  }
  return fallback;
}

/**
 * @brief 从 EncodableMap 读取整型参数 / Reads an integer argument from EncodableMap.
 */
int GetIntArg(const flutter::EncodableMap& map,
              const std::string& key,
              int fallback = 0) {
  auto it = map.find(flutter::EncodableValue(key));
  if (it != map.end()) {
    if (std::holds_alternative<int32_t>(it->second)) {
      return std::get<int32_t>(it->second);
    }
    if (std::holds_alternative<int64_t>(it->second)) {
      return static_cast<int>(std::get<int64_t>(it->second));
    }
  }
  return fallback;
}

/**
 * @brief 从 EncodableMap 读取 64 位整型参数 / Reads a 64-bit integer argument from EncodableMap.
 */
int64_t GetInt64Arg(const flutter::EncodableMap& map,
                    const std::string& key,
                    int64_t fallback = 0) {
  auto it = map.find(flutter::EncodableValue(key));
  if (it != map.end()) {
    if (std::holds_alternative<int64_t>(it->second)) {
      return std::get<int64_t>(it->second);
    }
    if (std::holds_alternative<int32_t>(it->second)) {
      return static_cast<int64_t>(std::get<int32_t>(it->second));
    }
  }
  return fallback;
}

/**
 * @brief 检查 EncodableMap 是否包含非空整数参数 / Checks if EncodableMap has a non-null integer value.
 */
bool HasInt64Arg(const flutter::EncodableMap& map, const std::string& key) {
  auto it = map.find(flutter::EncodableValue(key));
  return it != map.end() &&
         (std::holds_alternative<int64_t>(it->second) ||
          std::holds_alternative<int32_t>(it->second));
}

/**
 * @brief 将优先级字符串转换为数值等级 / Maps priority string to numeric rank.
 */
int PriorityLevel(const std::string& p) {
  if (p == "critical") return 3;
  if (p == "high") return 2;
  if (p == "normal") return 1;
  return 0;
}

/**
 * @brief 清理文件名中的非法字符与控制字符 / Sanitizes illegal filename and control characters.
 */
std::string SanitizeFileName(const std::string& name) {
  return DownloadFileHelper::SanitizeFileName(name, NowMs());
}

/**
 * @brief 从 URL 路径推断文件名 / Infers filename from URL path.
 */
std::string InferFileNameFromUrl(const std::string& url) {
  return DownloadFileHelper::InferFileNameFromUrl(url, NowMs());
}

/**
 * @brief 按冲突策略解析目标路径（uniqueName 避开成品、.part、.part.meta 与并发任务路径） / Resolves destination path.
 */
fs::path ResolveDestinationPath(const fs::path& dir,
                                const std::string& file_name,
                                const std::string& conflict_resolution,
                                const std::set<std::string>& reserved_paths) {
  return DownloadFileHelper::ResolveDestinationPath(
      dir, file_name, conflict_resolution, reserved_paths, NowMs());
}

/**
 * @brief 生成唯一任务 ID / Generates a unique Windows task identifier.
 */
std::string GenerateTaskId() {
  static std::atomic<uint64_t> seq{1};
  std::ostringstream oss;
  oss << "win_dl_" << NowMs() << "_" << seq.fetch_add(1);
  return oss.str();
}

/**
 * @brief 使用 CNG BCrypt 流式计算文件 MD5 或 SHA-256 哈希 / Computes streaming MD5 or SHA-256 checksum via CNG BCrypt.
 */
std::string ComputeFileChecksum(const fs::path& path,
                                const std::string& algorithm) {
  LPCWSTR alg_id = (algorithm == "md5" || algorithm == "MD5")
                       ? BCRYPT_MD5_ALGORITHM
                       : BCRYPT_SHA256_ALGORITHM;
  BCRYPT_ALG_HANDLE hAlg = nullptr;
  BCRYPT_HASH_HANDLE hHash = nullptr;
  if (BCryptOpenAlgorithmProvider(&hAlg, alg_id, nullptr, 0) != 0) {
    return "";
  }

  DWORD hash_obj_size = 0;
  DWORD data_len = 0;
  BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH,
                    reinterpret_cast<PUCHAR>(&hash_obj_size), sizeof(DWORD),
                    &data_len, 0);
  DWORD hash_len = 0;
  BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH,
                    reinterpret_cast<PUCHAR>(&hash_len), sizeof(DWORD),
                    &data_len, 0);

  std::vector<UCHAR> hash_obj(hash_obj_size);
  std::vector<UCHAR> hash_val(hash_len);

  if (BCryptCreateHash(hAlg, &hHash, hash_obj.data(), hash_obj_size, nullptr, 0,
                       0) != 0) {
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return "";
  }

  std::ifstream ifs(path, std::ios::binary);
  if (!ifs.is_open()) {
    BCryptDestroyHash(hHash);
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return "";
  }

  std::vector<char> buffer(32 * 1024);
  while (ifs.good()) {
    ifs.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    std::streamsize read_bytes = ifs.gcount();
    if (read_bytes > 0) {
      BCryptHashData(hHash, reinterpret_cast<PUCHAR>(buffer.data()),
                     static_cast<ULONG>(read_bytes), 0);
    }
  }

  BCryptFinishHash(hHash, hash_val.data(), hash_len, 0);
  BCryptDestroyHash(hHash);
  BCryptCloseAlgorithmProvider(hAlg, 0);

  std::ostringstream hex;
  hex << std::hex << std::setfill('0');
  for (UCHAR b : hash_val) {
    hex << std::setw(2) << static_cast<int>(b);
  }
  return hex.str();
}

/**
 * @brief 使用 GetDiskFreeSpaceExW 检查目标目录剩余空间 / Checks free disk space using GetDiskFreeSpaceExW.
 * @param dir_path 目标目录 UTF-8 路径 / Target directory UTF-8 path.
 * @param required_bytes 所需新增字节数 / Required additional bytes.
 * @return 空间充足返回 true / True if sufficient free space exists.
 */
bool HasEnoughDiskSpace(const std::string& dir_path, int64_t required_bytes) {
  if (required_bytes <= 0) return true;
  std::wstring wdir = Utf8ToWide(dir_path);
  ULARGE_INTEGER free_avail{};
  if (::GetDiskFreeSpaceExW(wdir.c_str(), &free_avail, nullptr, nullptr)) {
    return static_cast<int64_t>(free_avail.QuadPart) >= required_bytes;
  }
  return true;
}

/**
 * @brief 规划分片字节区间列表（零 Off-By-One 错误） / Plans contiguous byte ranges for a multipart download task.
 * @param total_bytes 文件总字节数 / Total file size in bytes.
 * @param config 生效的分片配置 / Effective multipart download configuration.
 * @return 按序号递增的分片状态列表 / Ordered vector of planned chunk states.
 */
std::vector<ChunkRecord> PlanChunks(int64_t total_bytes,
                                    const MultipartConfigRecord& config) {
  std::vector<ChunkRecord> out;
  if (total_bytes <= 0) return out;

  int chunk_count = 1;
  if (config.max_chunk_size_bytes > 0) {
    int64_t eff_min = (std::max<int64_t>)(1, config.min_chunk_size_bytes);
    int64_t chunk_sz = (std::max)(eff_min, config.max_chunk_size_bytes);
    int64_t cnt = (total_bytes + chunk_sz - 1) / chunk_sz;
    chunk_count = static_cast<int>(std::clamp<int64_t>(cnt, 1, 1024));
  } else {
    int64_t eff_min =
        (config.min_file_size_bytes > 0 &&
         config.min_file_size_bytes < config.min_chunk_size_bytes)
            ? (std::max<int64_t>)(1, config.min_file_size_bytes /
                                         (std::max)(1, config.threads_per_task))
            : (std::max<int64_t>)(1, config.min_chunk_size_bytes);
    int64_t max_by_size = (std::max<int64_t>)(1, total_bytes / eff_min);
    int64_t chosen =
        (std::min<int64_t>)(static_cast<int64_t>(config.threads_per_task),
                            max_by_size);
    chunk_count = static_cast<int>(std::clamp<int64_t>(chosen, 1, 16));
  }

  const int64_t base_size = total_bytes / chunk_count;
  const int64_t remainder = total_bytes % chunk_count;
  int64_t offset = 0;
  out.reserve(chunk_count);
  for (int i = 0; i < chunk_count; ++i) {
    const int64_t sz = base_size + (i < remainder ? 1 : 0);
    ChunkRecord c;
    c.index = i;
    c.start_byte = offset;
    c.end_byte = offset + sz - 1;
    c.downloaded_bytes = 0;
    c.status = "pending";
    c.retry_count = 0;
    out.push_back(c);
    offset = c.end_byte + 1;
  }
  return out;
}

/**
 * @brief 将 ASCII 字符串转为小写 / Converts an ASCII string to lowercase.
 * @param s 输入字符串 / Input string.
 * @return 小写字符串 / Lowercased string.
 */
std::string AsciiLower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return s;
}

/**
 * @brief 解析 HTTP Content-Range 响应头（bytes start-end/total） / Parses HTTP Content-Range header (`bytes start-end/total`).
 * @param header Content-Range 响应头值 / Raw Content-Range header value.
 * @param out_start 输出起始字节偏移 / Output start byte offset.
 * @param out_end 输出结束字节偏移 / Output end byte offset.
 * @param out_total 输出总字节数（未知为 -1） / Output total bytes (-1 if `*`).
 * @return 解析成功返回 true / True if parsed successfully.
 */
bool ParseContentRange(const std::string& header,
                       int64_t* out_start,
                       int64_t* out_end,
                       int64_t* out_total) {
  std::string lower = AsciiLower(header);
  auto bpos = lower.find("bytes");
  if (bpos == std::string::npos) return false;
  size_t pos = bpos + 5;
  while (pos < lower.size() && std::isspace(static_cast<unsigned char>(lower[pos]))) {
    ++pos;
  }
  auto dash = lower.find('-', pos);
  auto slash = lower.find('/', dash == std::string::npos ? pos : dash + 1);
  if (dash == std::string::npos || slash == std::string::npos) return false;
  int64_t start = 0;
  int64_t end = 0;
  if (!DownloadFileHelper::TryParseInt64(lower.substr(pos, dash - pos), &start) ||
      !DownloadFileHelper::TryParseInt64(
          lower.substr(dash + 1, slash - dash - 1), &end)) {
    return false;
  }
  std::string tail = lower.substr(slash + 1);
  while (!tail.empty() && std::isspace(static_cast<unsigned char>(tail.front()))) {
    tail.erase(tail.begin());
  }
  while (!tail.empty() && std::isspace(static_cast<unsigned char>(tail.back()))) {
    tail.pop_back();
  }
  int64_t total = -1;
  if (tail != "*" && !tail.empty()) {
    if (!DownloadFileHelper::TryParseInt64(tail, &total)) {
      return false;
    }
  }
  if (out_start) *out_start = start;
  if (out_end) *out_end = end;
  if (out_total) *out_total = total;
  return start >= 0 && end >= start;
}

/**
 * @brief 从 Content-Range 响应头解析文件总字节数 / Parses total bytes from HTTP Content-Range header.
 * @param header Content-Range 响应头值 / Raw Content-Range header value.
 * @return 文件总字节数，无法解析返回 -1 / Total bytes or -1.
 */
int64_t ParseTotalFromContentRange(const std::string& header) {
  int64_t total = -1;
  if (ParseContentRange(header, nullptr, nullptr, &total) && total > 0) {
    return total;
  }
  auto slash = header.find_last_of('/');
  if (slash == std::string::npos || slash + 1 >= header.size()) return -1;
  std::string tail = header.substr(slash + 1);
  while (!tail.empty() && std::isspace(static_cast<unsigned char>(tail.front()))) {
    tail.erase(tail.begin());
  }
  while (!tail.empty() && std::isspace(static_cast<unsigned char>(tail.back()))) {
    tail.pop_back();
  }
  if (tail == "*" || tail.empty()) return -1;
  int64_t parsed = -1;
  return DownloadFileHelper::TryParseInt64(tail, &parsed) ? parsed : -1;
}

/**
 * @brief 查询指定名称的 WinHTTP 响应头 / Queries a custom or standard WinHTTP response header.
 */
std::string QueryWinHttpHeader(HINTERNET hRequest, const wchar_t* name) {
  DWORD size = 0;
  WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CUSTOM, name, nullptr, &size,
                      WINHTTP_NO_HEADER_INDEX);
  if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) {
    return "";
  }
  std::wstring buf(size / sizeof(wchar_t), L'\0');
  if (!WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CUSTOM, name, &buf[0], &size,
                           WINHTTP_NO_HEADER_INDEX)) {
    return "";
  }
  while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
  return WideToUtf8(buf);
}

/**
 * @brief 原子写入 .part.meta Sidecar 元数据文件 / Atomically writes `.part.meta` sidecar metadata.
 */
void WriteSidecarMetadata(const std::string& save_path,
                          const SidecarMetadata& meta) {
  fs::path dest = fs::u8path(save_path + ".part.meta");
  fs::path tmp = fs::u8path(save_path + ".part.meta.tmp");
  std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
  if (!ofs.is_open()) return;
  ofs << "V1\t" << meta.url << "\t" << meta.total_bytes << "\t" << meta.etag
      << "\t" << meta.last_modified << "\t" << meta.chunks.size() << "\n";
  for (const auto& c : meta.chunks) {
    ofs << "C\t" << c.index << "\t" << c.start_byte << "\t" << c.end_byte
        << "\t" << c.downloaded_bytes << "\t" << c.status << "\t"
        << c.retry_count << "\n";
  }
  ofs.flush();
  const bool ok = ofs.good();
  ofs.close();
  if (!ok) {
    std::error_code ec;
    fs::remove(tmp, ec);
    return;
  }
  if (!::MoveFileExW(tmp.c_str(), dest.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    std::error_code ec;
    fs::remove(dest, ec);
    fs::rename(tmp, dest, ec);
  }
}

/**
 * @brief 读取并解析 .part.meta Sidecar 元数据文件 / Reads and parses `.part.meta` sidecar metadata.
 */
bool ReadSidecarMetadata(const std::string& save_path, SidecarMetadata* out) {
  if (!out) return false;
  fs::path meta_path = fs::u8path(save_path + ".part.meta");
  std::ifstream ifs(meta_path);
  if (!ifs.is_open()) return false;
  std::string line;
  if (!std::getline(ifs, line) || line.rfind("V1\t", 0) != 0) return false;
  std::vector<std::string> hdr;
  std::stringstream ss(line);
  std::string col;
  while (std::getline(ss, col, '\t')) hdr.push_back(col);
  if (hdr.size() < 6) return false;
  SidecarMetadata meta;
  meta.version = 1;
  meta.url = hdr[1];
  if (!DownloadFileHelper::TryParseInt64(hdr[2], &meta.total_bytes)) {
    return false;
  }
  meta.etag = hdr[3];
  meta.last_modified = hdr[4];
  while (std::getline(ifs, line)) {
    if (line.rfind("C\t", 0) != 0) continue;
    std::vector<std::string> cols;
    std::stringstream css(line);
    while (std::getline(css, col, '\t')) cols.push_back(col);
    if (cols.size() < 7) continue;
    ChunkRecord c;
    if (!DownloadFileHelper::TryParseInt(cols[1], &c.index) ||
        !DownloadFileHelper::TryParseInt64(cols[2], &c.start_byte) ||
        !DownloadFileHelper::TryParseInt64(cols[3], &c.end_byte) ||
        !DownloadFileHelper::TryParseInt64(cols[4], &c.downloaded_bytes) ||
        !DownloadFileHelper::TryParseInt(cols[6], &c.retry_count)) {
      return false;
    }
    c.status = cols[5];
    meta.chunks.push_back(c);
  }
  *out = std::move(meta);
  return true;
}

/**
 * @brief 删除 .part.meta 与 .part.meta.tmp 文件 / Deletes `.part.meta` and `.part.meta.tmp`.
 */
void DeleteSidecarFiles(const std::string& save_path) {
  std::error_code ec;
  fs::remove(fs::u8path(save_path + ".part.meta"), ec);
  fs::remove(fs::u8path(save_path + ".part.meta.tmp"), ec);
}

/**
 * @brief 预分配 Windows 文件大小并立即关闭初始化句柄 / Preallocates a file on Windows and closes the init handle.
 */
bool PreallocateWindowsFile(const fs::path& part_path, int64_t total_bytes) {
  HANDLE hFile = ::CreateFileW(
      part_path.c_str(), GENERIC_READ | GENERIC_WRITE,
      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
      FILE_ATTRIBUTE_NORMAL, nullptr);
  if (hFile == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER li{};
  li.QuadPart = total_bytes;
  bool ok = ::SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN) &&
            ::SetEndOfFile(hFile);
  ::CloseHandle(hFile);
  return ok;
}

/**
 * @brief 响应停止标志的可中断短时间片休眠 / Sleeps interruptibly in <=50ms slices.
 */
void SleepInterruptibly(int64_t delay_ms,
                        const std::atomic<bool>& stop1,
                        const std::atomic<bool>& stop2,
                        const std::atomic<bool>* stop3 = nullptr) {
  int64_t remaining = delay_ms;
  while (remaining > 0 && !stop1.load() && !stop2.load() &&
         (!stop3 || !stop3->load())) {
    int64_t slice = (std::min<int64_t>)(50, remaining);
    std::this_thread::sleep_for(std::chrono::milliseconds(slice));
    remaining -= slice;
  }
}

}  // namespace

// --- Struct Conversions ---

MultipartConfigRecord MultipartConfigRecord::FromMap(
    const flutter::EncodableMap* map) {
  MultipartConfigRecord cfg;
  if (!map) return cfg;
  cfg.enabled = GetBoolArg(*map, "enabled", true);
  cfg.threads_per_task =
      std::clamp(GetIntArg(*map, "threadsPerTask", 3), 1, 16);
  cfg.min_file_size_bytes = (std::max<int64_t>)(
      0, GetInt64Arg(*map, "minFileSizeBytes", 2LL * 1024LL * 1024LL));
  cfg.min_chunk_size_bytes = (std::max<int64_t>)(
      1, GetInt64Arg(*map, "minChunkSizeBytes", 512LL * 1024LL));
  cfg.max_chunk_size_bytes =
      (std::max<int64_t>)(0, GetInt64Arg(*map, "maxChunkSizeBytes", 0));
  cfg.probe_strategy = GetStringArg(*map, "probeStrategy", "rangeGet");
  cfg.chunk_max_retries = (std::max)(0, GetIntArg(*map, "chunkMaxRetries", 3));
  cfg.retry_base_delay_ms =
      (std::max<int64_t>)(100, GetInt64Arg(*map, "retryBaseDelayMs", 500));
  cfg.retry_max_delay_ms = (std::max<int64_t>)(
      cfg.retry_base_delay_ms, GetInt64Arg(*map, "retryMaxDelayMs", 5000));
  cfg.fallback_to_single_stream =
      GetBoolArg(*map, "fallbackToSingleStream", true);
  cfg.validate_range_consistency =
      GetBoolArg(*map, "validateRangeConsistency", true);
  cfg.preallocate_file = GetBoolArg(*map, "preallocateFile", true);
  return cfg;
}

flutter::EncodableMap ChunkRecord::ToMap() const {
  flutter::EncodableMap m;
  m[flutter::EncodableValue("index")] = flutter::EncodableValue(index);
  m[flutter::EncodableValue("startByte")] = flutter::EncodableValue(start_byte);
  m[flutter::EncodableValue("endByte")] = flutter::EncodableValue(end_byte);
  m[flutter::EncodableValue("downloadedBytes")] =
      flutter::EncodableValue(downloaded_bytes);
  m[flutter::EncodableValue("status")] = flutter::EncodableValue(status);
  m[flutter::EncodableValue("retryCount")] =
      flutter::EncodableValue(retry_count);
  return m;
}

bool SidecarMetadata::IsValidFor(const std::string& expected_url) const {
  if (url != expected_url || total_bytes <= 0 || chunks.empty()) return false;
  int64_t expected_start = 0;
  int expected_index = 0;
  for (const auto& c : chunks) {
    if (c.index != expected_index) {
      return false;
    }
    ++expected_index;
    if (c.start_byte != expected_start || c.end_byte < c.start_byte) {
      return false;
    }
    if (c.downloaded_bytes < 0 || c.downloaded_bytes > c.TotalBytes()) {
      return false;
    }
    expected_start = c.end_byte + 1;
  }
  return expected_start == total_bytes;
}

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
  cfg.enabled = GetBoolArg(*map, "enabled", true);
  cfg.title = GetStringArg(*map, "title", "");
  cfg.running_body = GetStringArg(*map, "runningBody", "");
  cfg.completed_body = GetStringArg(*map, "completedBody", "");
  cfg.failed_body = GetStringArg(*map, "failedBody", "");
  cfg.show_progress = GetBoolArg(*map, "showProgress", true);
  return cfg;
}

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

flutter::EncodableMap TaskRecord::ToMap() const {
  flutter::EncodableMap m;
  m[flutter::EncodableValue("taskId")] = flutter::EncodableValue(task_id);
  m[flutter::EncodableValue("url")] = flutter::EncodableValue(url);
  m[flutter::EncodableValue("saveDirectory")] =
      flutter::EncodableValue(save_directory);
  m[flutter::EncodableValue("fileName")] = flutter::EncodableValue(file_name);
  m[flutter::EncodableValue("savePath")] = flutter::EncodableValue(save_path);
  m[flutter::EncodableValue("status")] = flutter::EncodableValue(status);
  m[flutter::EncodableValue("group")] = flutter::EncodableValue(group);
  m[flutter::EncodableValue("priority")] = flutter::EncodableValue(priority);
  m[flutter::EncodableValue("conflictResolution")] =
      flutter::EncodableValue(conflict_resolution);
  m[flutter::EncodableValue("downloadedBytes")] =
      flutter::EncodableValue(downloaded_bytes);
  m[flutter::EncodableValue("totalBytes")] =
      flutter::EncodableValue(total_bytes);
  m[flutter::EncodableValue("progress")] = flutter::EncodableValue(progress);
  m[flutter::EncodableValue("bytesPerSecond")] =
      flutter::EncodableValue(bytes_per_second);
  m[flutter::EncodableValue("estimatedRemainingMs")] =
      flutter::EncodableValue(estimated_remaining_ms);
  m[flutter::EncodableValue("retryCount")] =
      flutter::EncodableValue(retry_count);
  m[flutter::EncodableValue("maxRetries")] =
      flutter::EncodableValue(max_retries);
  m[flutter::EncodableValue("supportsResume")] =
      flutter::EncodableValue(supports_resume);
  m[flutter::EncodableValue("requiresUnmeteredNetwork")] =
      flutter::EncodableValue(requires_unmetered_network);
  m[flutter::EncodableValue("expectedChecksum")] =
      expected_checksum.empty() ? flutter::EncodableValue()
                                : flutter::EncodableValue(expected_checksum);
  m[flutter::EncodableValue("checksumAlgorithm")] =
      flutter::EncodableValue(checksum_algorithm);
  m[flutter::EncodableValue("computedChecksum")] =
      computed_checksum.empty() ? flutter::EncodableValue()
                                : flutter::EncodableValue(computed_checksum);
  m[flutter::EncodableValue("mimeType")] =
      mime_type.empty() ? flutter::EncodableValue()
                        : flutter::EncodableValue(mime_type);
  m[flutter::EncodableValue("eTag")] =
      etag.empty() ? flutter::EncodableValue() : flutter::EncodableValue(etag);
  m[flutter::EncodableValue("error")] =
      error.has_error ? flutter::EncodableValue(error.ToMap())
                      : flutter::EncodableValue();
  m[flutter::EncodableValue("createdAtMs")] =
      flutter::EncodableValue(created_at_ms);
  m[flutter::EncodableValue("updatedAtMs")] =
      flutter::EncodableValue(updated_at_ms);
  m[flutter::EncodableValue("completedAtMs")] =
      completed_at_ms > 0 ? flutter::EncodableValue(completed_at_ms)
                          : flutter::EncodableValue();

  flutter::EncodableMap h_map;
  for (const auto& kv : headers) {
    h_map[flutter::EncodableValue(kv.first)] =
        flutter::EncodableValue(kv.second);
  }
  m[flutter::EncodableValue("headers")] = flutter::EncodableValue(h_map);

  flutter::EncodableMap meta_map;
  for (const auto& kv : metadata) {
    meta_map[flutter::EncodableValue(kv.first)] =
        flutter::EncodableValue(kv.second);
  }
  m[flutter::EncodableValue("metadata")] = flutter::EncodableValue(meta_map);
  m[flutter::EncodableValue("notificationConfig")] =
      flutter::EncodableValue(notification_config.ToMap());
  m[flutter::EncodableValue("isMultipart")] =
      flutter::EncodableValue(is_multipart);
  m[flutter::EncodableValue("chunkCount")] =
      flutter::EncodableValue(chunk_count);
  m[flutter::EncodableValue("activeChunkCount")] =
      flutter::EncodableValue(active_chunk_count);
  flutter::EncodableList chunk_list;
  for (const auto& c : chunks) {
    chunk_list.push_back(flutter::EncodableValue(c.ToMap()));
  }
  m[flutter::EncodableValue("chunks")] = flutter::EncodableValue(chunk_list);
  return m;
}

// --- ConnectionPermitPool & BandwidthLimiter ---

ConnectionPermitPool::
    ConnectionPermitPool(int initial_max)
    : max_permits_(std::clamp(initial_max, 1, 64)) {}

void ConnectionPermitPool::
    UpdateMaxPermits(int new_max) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    max_permits_ = std::clamp(new_max, 1, 64);
  }
  cv_.notify_all();
}

bool ConnectionPermitPool::Acquire(
    const std::shared_ptr<WorkerControl>& control,
    const std::atomic<bool>& shutting_down,
    const std::atomic<bool>* abort_flag) {
  std::unique_lock<std::mutex> lock(mu_);
  while (in_use_ >= max_permits_) {
    if (control->stopped.load() || shutting_down.load() ||
        (abort_flag && abort_flag->load())) {
      return false;
    }
    cv_.wait_for(lock, std::chrono::milliseconds(50));
  }
  if (control->stopped.load() || shutting_down.load() ||
      (abort_flag && abort_flag->load())) {
    return false;
  }
  ++in_use_;
  return true;
}

void ConnectionPermitPool::Release() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (in_use_ > 0) --in_use_;
  }
  cv_.notify_all();
}

BandwidthLimiter::BandwidthLimiter(
    int64_t bytes_per_sec)
    : bytes_per_sec_((std::max<int64_t>)(0, bytes_per_sec)),
      available_tokens_(static_cast<double>((std::max<int64_t>)(0, bytes_per_sec))),
      last_refill_ms_(NowMs()) {}

void BandwidthLimiter::UpdateRate(
    int64_t new_rate) {
  std::lock_guard<std::mutex> lock(mu_);
  const int64_t clamped = (std::max<int64_t>)(0, new_rate);
  bytes_per_sec_.store(clamped);
  available_tokens_ = static_cast<double>(clamped);
  last_refill_ms_ = NowMs();
}

void BandwidthLimiter::Consume(
    int64_t bytes,
    const std::shared_ptr<WorkerControl>& control,
    const std::atomic<bool>& shutting_down,
    const std::atomic<bool>* abort_flag) {
  const int64_t rate = bytes_per_sec_.load();
  if (rate <= 0 || bytes <= 0) return;
  int64_t sleep_ms = 0;
  {
    std::lock_guard<std::mutex> lock(mu_);
    const int64_t now = NowMs();
    const double elapsed_sec =
        static_cast<double>((std::max<int64_t>)(0, now - last_refill_ms_)) /
        1000.0;
    last_refill_ms_ = now;
    available_tokens_ = (std::min)(static_cast<double>(rate),
                                   available_tokens_ + elapsed_sec * rate);
    available_tokens_ -= static_cast<double>(bytes);
    if (available_tokens_ < 0.0) {
      sleep_ms = (std::max<int64_t>)(
          1, static_cast<int64_t>((-available_tokens_ / rate) * 1000.0));
    }
  }
  if (sleep_ms > 0) {
    SleepInterruptibly(sleep_ms, control->stopped, shutting_down, abort_flag);
  }
}

// --- WorkerControl ---

bool WorkerControl::AttachRequest(
    void* req) {
  std::lock_guard<std::mutex> lock(request_mutex);
  if (stopped.load() || req == nullptr) {
    return false;
  }
  active_requests.push_back(req);
  return true;
}

void WorkerControl::
    DetachAndCloseRequest(void* req) {
  if (!req) return;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(request_mutex);
    auto it = std::find(active_requests.begin(), active_requests.end(), req);
    if (it != active_requests.end()) {
      active_requests.erase(it);
      found = true;
    }
  }
  if (found) {
    WinHttpCloseHandle(static_cast<HINTERNET>(req));
  }
}

void WorkerControl::
    DisconnectAllRequests() {
  std::vector<void*> to_close;
  {
    std::lock_guard<std::mutex> lock(request_mutex);
    to_close.swap(active_requests);
  }
  for (void* req : to_close) {
    if (req) WinHttpCloseHandle(static_cast<HINTERNET>(req));
  }
}

void WorkerControl::Cancel(
    bool delete_partial) {
  if (delete_partial) {
    delete_partial_on_exit.store(true);
  }
  stopped.store(true);
  DisconnectAllRequests();
}

// --- Plugin Implementation ---

void XueHuaNaviteBackgroundDownloaderPlugin::RegisterWithRegistrar(
    flutter::PluginRegistrarWindows* registrar) {
  auto method_channel =
      std::make_unique<flutter::MethodChannel<flutter::EncodableValue>>(
          registrar->messenger(),
          "com.kurban.xue_hua_navite_background_downloader/methods",
          &flutter::StandardMethodCodec::GetInstance());

  auto event_channel =
      std::make_unique<flutter::EventChannel<flutter::EncodableValue>>(
          registrar->messenger(),
          "com.kurban.xue_hua_navite_background_downloader/events",
          &flutter::StandardMethodCodec::GetInstance());

  auto plugin = std::make_unique<XueHuaNaviteBackgroundDownloaderPlugin>();
  auto* plugin_ptr = plugin.get();

  method_channel->SetMethodCallHandler(
      [plugin_ptr](const auto& call, auto result) {
        plugin_ptr->HandleMethodCall(call, std::move(result));
      });

  auto handler = std::make_unique<
      flutter::StreamHandlerFunctions<flutter::EncodableValue>>(
      [plugin_ptr](
          const flutter::EncodableValue* /*arguments*/,
          std::unique_ptr<flutter::EventSink<flutter::EncodableValue>>&& events)
          -> std::unique_ptr<flutter::StreamHandlerError<flutter::EncodableValue>> {
        std::lock_guard<std::mutex> lock(plugin_ptr->sink_mutex_);
        plugin_ptr->event_sink_ = std::move(events);
        return nullptr;
      },
      [plugin_ptr](const flutter::EncodableValue* /*arguments*/)
          -> std::unique_ptr<flutter::StreamHandlerError<flutter::EncodableValue>> {
        std::lock_guard<std::mutex> lock(plugin_ptr->sink_mutex_);
        plugin_ptr->event_sink_.reset();
        return nullptr;
      });
  event_channel->SetStreamHandler(std::move(handler));

  plugin_ptr->StartEventDispatcher();
  registrar->AddPlugin(std::move(plugin));
}

XueHuaNaviteBackgroundDownloaderPlugin::XueHuaNaviteBackgroundDownloaderPlugin() {
  std::lock_guard<std::mutex> lock(state_mutex_);
  LoadPersistedTasksLocked();
}

XueHuaNaviteBackgroundDownloaderPlugin::~XueHuaNaviteBackgroundDownloaderPlugin() {
  shutting_down_.store(true);
  std::vector<std::shared_ptr<WorkerControl>> controls_to_cancel;
  std::vector<WorkerThreadEntry> threads_to_join;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    for (auto& kv : active_stop_flags_) {
      controls_to_cancel.push_back(kv.second);
    }
    threads_to_join.swap(worker_threads_);
  }
  for (auto& ctrl : controls_to_cancel) {
    if (ctrl) ctrl->Cancel();
  }
  StopEventDispatcher();
  for (auto& entry : threads_to_join) {
    if (entry.thread.joinable()) {
      entry.thread.join();
    }
  }
}

void XueHuaNaviteBackgroundDownloaderPlugin::HandleMethodCall(
    const flutter::MethodCall<flutter::EncodableValue>& method_call,
    std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result) {
  const std::string& method = method_call.method_name();
  const auto* args =
      std::get_if<flutter::EncodableMap>(method_call.arguments());

  if (method == "configure") {
    if (args) {
      std::lock_guard<std::mutex> lock(state_mutex_);
      max_concurrent_tasks_ =
          std::clamp(GetIntArg(*args, "maxConcurrentTasks", 3), 1, 16);
      connect_timeout_ms_ =
          (std::max)(1000, GetIntArg(*args, "connectTimeoutMs", 15000));
      read_timeout_ms_ =
          (std::max)(1000, GetIntArg(*args, "readTimeoutMs", 30000));
      progress_update_interval_ms_ = (std::max<int64_t>)(
          50, GetIntArg(*args, "progressUpdateIntervalMs", 250));
      enable_notifications_ = GetBoolArg(*args, "enableNotifications", true);
      user_agent_ = GetStringArg(
          *args, "userAgent", "XueHuaNativeBackgroundDownloader/1.2.0");
      auto_resume_on_startup_ = GetBoolArg(*args, "autoResumeOnStartup", false);

      auto hit = args->find(flutter::EncodableValue("defaultHeaders"));
      if (hit != args->end() &&
          std::holds_alternative<flutter::EncodableMap>(hit->second)) {
        default_headers_.clear();
        for (const auto& kv : std::get<flutter::EncodableMap>(hit->second)) {
          if (std::holds_alternative<std::string>(kv.first) &&
              std::holds_alternative<std::string>(kv.second)) {
            default_headers_[std::get<std::string>(kv.first)] =
                std::get<std::string>(kv.second);
          }
        }
      }

      auto mpit = args->find(flutter::EncodableValue("multipartConfig"));
      if (mpit != args->end() &&
          std::holds_alternative<flutter::EncodableMap>(mpit->second)) {
        multipart_config_ = MultipartConfigRecord::FromMap(
            &std::get<flutter::EncodableMap>(mpit->second));
      }
      max_total_connections_ =
          std::clamp(GetIntArg(*args, "maxTotalConnections", 12), 1, 64);
      connection_pool_.UpdateMaxPermits(max_total_connections_);
      max_bytes_per_second_ =
          (std::max<int64_t>)(0, GetInt64Arg(*args, "maxBytesPerSecond", 0));
      global_bandwidth_limiter_.UpdateRate(max_bytes_per_second_);
      buffer_size_bytes_ = std::clamp(
          GetIntArg(*args, "bufferSizeBytes", 64 * 1024), 8192, 1048576);
      check_disk_space_ = GetBoolArg(*args, "checkDiskSpace", true);
      max_redirects_ =
          std::clamp(GetIntArg(*args, "maxRedirects", 10), 0, 30);

      if (auto_resume_on_startup_ && !startup_interrupted_task_ids_.empty()) {
        std::set<std::string> interrupted = std::move(startup_interrupted_task_ids_);
        startup_interrupted_task_ids_.clear();
        bool resumed_any = false;
        const int64_t now = NowMs();
        for (const auto& id : interrupted) {
          auto it = tasks_.find(id);
          if (it != tasks_.end() && it->second.status == "paused") {
            it->second.status = "queued";
            it->second.updated_at_ms = now;
            EmitTaskUpdate(it->second);
            resumed_any = true;
          }
        }
        if (resumed_any) {
          PersistTasksLocked();
        }
      }

      ScheduleQueueLocked();
    }
    result->Success();
    return;
  }

  if (method == "getCapabilities") {
    flutter::EncodableMap caps;
    caps[flutter::EncodableValue("platform")] =
        flutter::EncodableValue("windows");
    caps[flutter::EncodableValue("nativeEngine")] =
        flutter::EncodableValue("WinHTTP + CNG BCrypt");
    caps[flutter::EncodableValue("supportsBackgroundExecution")] =
        flutter::EncodableValue(true);
    caps[flutter::EncodableValue("supportsPauseResume")] =
        flutter::EncodableValue(true);
    caps[flutter::EncodableValue("supportsSystemNotifications")] =
        flutter::EncodableValue(true);
    caps[flutter::EncodableValue("supportsPersistence")] =
        flutter::EncodableValue(true);
    caps[flutter::EncodableValue("supportsChecksumVerification")] =
        flutter::EncodableValue(true);
    caps[flutter::EncodableValue("supportsNetworkConstraints")] =
        flutter::EncodableValue(true);
    caps[flutter::EncodableValue("defaultDownloadDirectory")] =
        flutter::EncodableValue(GetDefaultDownloadDirectory());
    caps[flutter::EncodableValue("taskStorePath")] =
        flutter::EncodableValue(GetPersistenceFilePath());
    caps[flutter::EncodableValue("supportsMultipartDownload")] =
        flutter::EncodableValue(true);
    caps[flutter::EncodableValue("maxThreadsPerTask")] =
        flutter::EncodableValue(16);
    caps[flutter::EncodableValue("supportsBandwidthThrottling")] =
        flutter::EncodableValue(true);
    result->Success(flutter::EncodableValue(caps));
    return;
  }

  if (method == "requestNotificationPermission") {
    result->Success(flutter::EncodableValue(true));
    return;
  }

  if (method == "enqueue") {
    if (!args) {
      result->Error("invalid_arguments", "Expected request map");
      return;
    }
    flutter::EncodableMap rec_map;
    std::vector<std::shared_ptr<WorkerControl>> controls_to_cancel;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      TaskRecord rec = CreateOrResetTaskLocked(*args, &controls_to_cancel);
      ScheduleQueueLocked();
      rec_map = rec.ToMap();
    }
    for (auto& ctrl : controls_to_cancel) {
      if (ctrl) ctrl->Cancel();
    }
    result->Success(flutter::EncodableValue(rec_map));
    return;
  }

  if (method == "enqueueAll") {
    flutter::EncodableList created;
    std::vector<std::shared_ptr<WorkerControl>> controls_to_cancel;
    if (args) {
      auto it = args->find(flutter::EncodableValue("requests"));
      if (it != args->end() &&
          std::holds_alternative<flutter::EncodableList>(it->second)) {
        std::lock_guard<std::mutex> lock(state_mutex_);
        for (const auto& item :
             std::get<flutter::EncodableList>(it->second)) {
          if (std::holds_alternative<flutter::EncodableMap>(item)) {
            TaskRecord rec = CreateOrResetTaskLocked(
                std::get<flutter::EncodableMap>(item), &controls_to_cancel);
            created.push_back(flutter::EncodableValue(rec.ToMap()));
          }
        }
        ScheduleQueueLocked();
      }
    }
    for (auto& ctrl : controls_to_cancel) {
      if (ctrl) ctrl->Cancel();
    }
    result->Success(flutter::EncodableValue(created));
    return;
  }

  if (method == "pause") {
    std::string task_id = args ? GetStringArg(*args, "taskId") : "";
    bool has_rec = false;
    flutter::EncodableMap rec_map;
    std::vector<std::shared_ptr<WorkerControl>> controls_to_cancel;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      TaskRecord* rec = PauseLocked(task_id, &controls_to_cancel);
      ScheduleQueueLocked();
      if (rec) {
        has_rec = true;
        rec_map = rec->ToMap();
      }
    }
    for (auto& ctrl : controls_to_cancel) {
      if (ctrl) ctrl->Cancel();
    }
    if (has_rec) {
      result->Success(flutter::EncodableValue(rec_map));
    } else {
      result->Success();
    }
    return;
  }

  if (method == "resume") {
    std::string task_id = args ? GetStringArg(*args, "taskId") : "";
    std::lock_guard<std::mutex> lock(state_mutex_);
    TaskRecord* rec = ResumeLocked(task_id);
    ScheduleQueueLocked();
    if (rec) {
      result->Success(flutter::EncodableValue(rec->ToMap()));
    } else {
      result->Success();
    }
    return;
  }

  if (method == "cancel") {
    std::string task_id = args ? GetStringArg(*args, "taskId") : "";
    bool del = args ? GetBoolArg(*args, "deletePartialFile", true) : true;
    bool has_rec = false;
    flutter::EncodableMap rec_map;
    std::vector<std::shared_ptr<WorkerControl>> controls_to_cancel;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      TaskRecord* rec = CancelLocked(task_id, del, &controls_to_cancel);
      ScheduleQueueLocked();
      if (rec) {
        has_rec = true;
        rec_map = rec->ToMap();
      }
    }
    for (auto& ctrl : controls_to_cancel) {
      if (ctrl) ctrl->Cancel();
    }
    if (has_rec) {
      result->Success(flutter::EncodableValue(rec_map));
    } else {
      result->Success();
    }
    return;
  }

  if (method == "retry") {
    std::string task_id = args ? GetStringArg(*args, "taskId") : "";
    bool has_rec = false;
    flutter::EncodableMap rec_map;
    std::vector<std::shared_ptr<WorkerControl>> controls_to_cancel;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      TaskRecord* rec = RetryLocked(task_id, &controls_to_cancel);
      ScheduleQueueLocked();
      if (rec) {
        has_rec = true;
        rec_map = rec->ToMap();
      }
    }
    for (auto& ctrl : controls_to_cancel) {
      if (ctrl) ctrl->Cancel();
    }
    if (has_rec) {
      result->Success(flutter::EncodableValue(rec_map));
    } else {
      result->Success();
    }
    return;
  }

  if (method == "removeTask") {
    std::string task_id = args ? GetStringArg(*args, "taskId") : "";
    bool del = args ? GetBoolArg(*args, "deleteFile", false) : false;
    bool ok = false;
    std::vector<std::shared_ptr<WorkerControl>> controls_to_cancel;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      ok = RemoveTaskLocked(task_id, del, &controls_to_cancel);
      ScheduleQueueLocked();
    }
    for (auto& ctrl : controls_to_cancel) {
      if (ctrl) ctrl->Cancel();
    }
    result->Success(flutter::EncodableValue(ok));
    return;
  }

  if (method == "pauseAll") {
    std::string group = args ? GetStringArg(*args, "group") : "";
    flutter::EncodableList list;
    std::vector<std::shared_ptr<WorkerControl>> controls_to_cancel;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      for (auto& kv : tasks_) {
        if (!group.empty() && kv.second.group != group) continue;
        if (kv.second.status == "queued" || kv.second.status == "running") {
          if (TaskRecord* p = PauseLocked(kv.first, &controls_to_cancel)) {
            list.push_back(flutter::EncodableValue(p->ToMap()));
          }
        }
      }
      ScheduleQueueLocked();
    }
    for (auto& ctrl : controls_to_cancel) {
      if (ctrl) ctrl->Cancel();
    }
    result->Success(flutter::EncodableValue(list));
    return;
  }

  if (method == "resumeAll") {
    std::string group = args ? GetStringArg(*args, "group") : "";
    flutter::EncodableList list;
    std::lock_guard<std::mutex> lock(state_mutex_);
    for (auto& kv : tasks_) {
      if (!group.empty() && kv.second.group != group) continue;
      if (kv.second.status == "paused") {
        if (TaskRecord* r = ResumeLocked(kv.first)) {
          list.push_back(flutter::EncodableValue(r->ToMap()));
        }
      }
    }
    ScheduleQueueLocked();
    result->Success(flutter::EncodableValue(list));
    return;
  }

  if (method == "cancelAll") {
    std::string group = args ? GetStringArg(*args, "group") : "";
    bool del = args ? GetBoolArg(*args, "deletePartialFiles", true) : true;
    flutter::EncodableList list;
    std::vector<std::shared_ptr<WorkerControl>> controls_to_cancel;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      for (auto& kv : tasks_) {
        if (!group.empty() && kv.second.group != group) continue;
        if (kv.second.status == "queued" || kv.second.status == "running" ||
            kv.second.status == "paused") {
          if (TaskRecord* c =
                  CancelLocked(kv.first, del, &controls_to_cancel)) {
            list.push_back(flutter::EncodableValue(c->ToMap()));
          }
        }
      }
      ScheduleQueueLocked();
    }
    for (auto& ctrl : controls_to_cancel) {
      if (ctrl) ctrl->Cancel();
    }
    result->Success(flutter::EncodableValue(list));
    return;
  }

  if (method == "clearCompleted") {
    std::string group = args ? GetStringArg(*args, "group") : "";
    bool del = args ? GetBoolArg(*args, "deleteFiles", false) : false;
    int removed_count = 0;
    std::lock_guard<std::mutex> lock(state_mutex_);
    for (auto it = tasks_.begin(); it != tasks_.end();) {
      if ((group.empty() || it->second.group == group) &&
          it->second.status == "completed") {
        if (del) {
          std::error_code ec;
          fs::remove(fs::u8path(it->second.save_path), ec);
        }
        it = tasks_.erase(it);
        removed_count++;
      } else {
        ++it;
      }
    }
    if (removed_count > 0) PersistTasksLocked();
    result->Success(flutter::EncodableValue(removed_count));
    return;
  }

  if (method == "getTask") {
    std::string task_id = args ? GetStringArg(*args, "taskId") : "";
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = tasks_.find(task_id);
    if (it != tasks_.end()) {
      result->Success(flutter::EncodableValue(it->second.ToMap()));
    } else {
      result->Success();
    }
    return;
  }

  if (method == "getAllTasks") {
    std::string group = args ? GetStringArg(*args, "group") : "";
    flutter::EncodableList list;
    std::lock_guard<std::mutex> lock(state_mutex_);
    for (const auto& kv : tasks_) {
      if (!group.empty() && kv.second.group != group) continue;
      list.push_back(flutter::EncodableValue(kv.second.ToMap()));
    }
    result->Success(flutter::EncodableValue(list));
    return;
  }

  result->NotImplemented();
}

void XueHuaNaviteBackgroundDownloaderPlugin::SyncDownloadedBytesFromDiskLocked(
    TaskRecord* rec) {
  if (!rec) return;
  fs::path part_path = fs::u8path(rec->save_path + ".part");
  fs::path meta_path = fs::u8path(rec->save_path + ".part.meta");
  std::error_code ec;
  if (!fs::exists(part_path, ec)) {
    rec->downloaded_bytes = 0;
    rec->progress = 0.0;
    rec->etag.clear();
    rec->last_modified.clear();
    rec->is_multipart = false;
    rec->chunk_count = 1;
    rec->chunks.clear();
    DeleteSidecarFiles(rec->save_path);
    return;
  }
  if (fs::exists(meta_path, ec)) {
    SidecarMetadata sidecar;
    if (ReadSidecarMetadata(rec->save_path, &sidecar) &&
        sidecar.IsValidFor(rec->url)) {
      int64_t sum = 0;
      for (auto& c : sidecar.chunks) {
        if (c.status == "running") c.status = "paused";
        sum += c.downloaded_bytes;
      }
      rec->is_multipart = true;
      rec->chunk_count = static_cast<int>(sidecar.chunks.size());
      rec->total_bytes = sidecar.total_bytes;
      rec->downloaded_bytes = sum;
      rec->chunks = sidecar.chunks;
      if (sidecar.total_bytes > 0) {
        rec->progress = std::clamp(static_cast<double>(sum) /
                                       static_cast<double>(sidecar.total_bytes),
                                   0.0, 1.0);
      }
      return;
    }
    // 损坏或失配的 .part.meta 严禁回退读取预分配 .part 大小，必须清理并归零
    fs::remove(part_path, ec);
    DeleteSidecarFiles(rec->save_path);
    rec->downloaded_bytes = 0;
    rec->progress = 0.0;
    rec->etag.clear();
    rec->last_modified.clear();
    rec->is_multipart = false;
    rec->chunk_count = 1;
    rec->chunks.clear();
    return;
  }
  rec->downloaded_bytes = static_cast<int64_t>(fs::file_size(part_path, ec));
  if (rec->total_bytes > 0) {
    rec->progress =
        std::clamp(static_cast<double>(rec->downloaded_bytes) /
                       static_cast<double>(rec->total_bytes),
                   0.0, 1.0);
  }
}

TaskRecord XueHuaNaviteBackgroundDownloaderPlugin::CreateOrResetTaskLocked(
    const flutter::EncodableMap& args,
    std::vector<std::shared_ptr<WorkerControl>>* controls_to_cancel) {
  std::string url = GetStringArg(args, "url");
  std::string task_id = GetStringArg(args, "taskId");
  if (task_id.empty()) task_id = GenerateTaskId();

  auto active_it = active_stop_flags_.find(task_id);
  if (active_it != active_stop_flags_.end()) {
    active_it->second->delete_partial_on_exit.store(true);
    active_it->second->stopped.store(true);
    if (controls_to_cancel) {
      controls_to_cancel->push_back(active_it->second);
    }
  }

  std::error_code ec;
  auto prev_it = tasks_.find(task_id);
  if (prev_it != tasks_.end() && !prev_it->second.save_path.empty()) {
    fs::remove(fs::u8path(prev_it->second.save_path + ".part"), ec);
    DeleteSidecarFiles(prev_it->second.save_path);
  }

  std::string raw_dir = GetStringArg(args, "saveDirectory");
  if (raw_dir.empty()) raw_dir = GetDefaultDownloadDirectory();
  fs::path dir_path = fs::u8path(raw_dir);
  fs::create_directories(dir_path, ec);

  std::string file_name = GetStringArg(args, "fileName");
  if (file_name.empty()) {
    file_name = InferFileNameFromUrl(url);
  } else {
    file_name = SanitizeFileName(file_name);
  }

  std::string conflict = GetStringArg(args, "conflictResolution", "overwrite");
  startup_interrupted_task_ids_.erase(task_id);
  fs::path final_path = ResolveDestinationPath(
      dir_path, file_name, conflict, ReservedTaskPathsLocked(task_id));
  fs::remove(fs::u8path(final_path.u8string() + ".part"), ec);
  DeleteSidecarFiles(final_path.u8string());

  TaskRecord rec;
  rec.task_id = task_id;
  rec.url = url;
  rec.save_directory = dir_path.u8string();
  rec.file_name = final_path.filename().u8string();
  rec.save_path = final_path.u8string();
  rec.status = "queued";
  rec.group = GetStringArg(args, "group", "default");
  rec.priority = GetStringArg(args, "priority", "normal");
  rec.conflict_resolution = conflict;
  rec.method = GetStringArg(args, "method", "GET");
  rec.post_body = GetStringArg(args, "postBody", "");
  rec.max_retries = (std::max)(0, GetIntArg(args, "maxRetries", 2));
  rec.allow_pause = GetBoolArg(args, "allowPause", true);
  rec.supports_resume = rec.allow_pause;
  rec.requires_unmetered_network =
      GetBoolArg(args, "requiresUnmeteredNetwork", false);
  rec.expected_checksum = GetStringArg(args, "expectedChecksum", "");
  rec.checksum_algorithm = GetStringArg(args, "checksumAlgorithm", "sha256");
  rec.created_at_ms = NowMs();
  rec.updated_at_ms = rec.created_at_ms;

  auto mpit = args.find(flutter::EncodableValue("multipartConfig"));
  if (mpit != args.end() &&
      std::holds_alternative<flutter::EncodableMap>(mpit->second)) {
    rec.has_multipart_override = true;
    rec.multipart_config = MultipartConfigRecord::FromMap(
        &std::get<flutter::EncodableMap>(mpit->second));
  }
  if (HasInt64Arg(args, "maxBytesPerSecond")) {
    rec.has_max_bytes_per_second = true;
    rec.max_bytes_per_second =
        (std::max<int64_t>)(0, GetInt64Arg(args, "maxBytesPerSecond", 0));
  }
  if (HasInt64Arg(args, "retryBaseDelayMs")) {
    rec.has_retry_base_delay_ms = true;
    rec.retry_base_delay_ms =
        (std::max<int64_t>)(100, GetInt64Arg(args, "retryBaseDelayMs", 500));
  }
  if (HasInt64Arg(args, "expectedFileSize")) {
    int64_t exp_sz = GetInt64Arg(args, "expectedFileSize", -1);
    if (exp_sz > 0) {
      rec.has_expected_file_size = true;
      rec.expected_file_size = exp_sz;
      rec.total_bytes = exp_sz;
    }
  }

  rec.headers = default_headers_;
  auto hit = args.find(flutter::EncodableValue("headers"));
  if (hit != args.end() &&
      std::holds_alternative<flutter::EncodableMap>(hit->second)) {
    for (const auto& kv : std::get<flutter::EncodableMap>(hit->second)) {
      if (std::holds_alternative<std::string>(kv.first) &&
          std::holds_alternative<std::string>(kv.second)) {
        rec.headers[std::get<std::string>(kv.first)] =
            std::get<std::string>(kv.second);
      }
    }
  }

  auto mit = args.find(flutter::EncodableValue("metadata"));
  if (mit != args.end() &&
      std::holds_alternative<flutter::EncodableMap>(mit->second)) {
    for (const auto& kv : std::get<flutter::EncodableMap>(mit->second)) {
      if (std::holds_alternative<std::string>(kv.first) &&
          std::holds_alternative<std::string>(kv.second)) {
        rec.metadata[std::get<std::string>(kv.first)] =
            std::get<std::string>(kv.second);
      }
    }
  }

  auto nit = args.find(flutter::EncodableValue("notificationConfig"));
  if (nit != args.end() &&
      std::holds_alternative<flutter::EncodableMap>(nit->second)) {
    rec.notification_config = NotificationConfigRecord::FromMap(
        &std::get<flutter::EncodableMap>(nit->second));
  }

  tasks_[task_id] = rec;
  PersistTasksLocked();
  EmitTaskUpdate(rec);
  return rec;
}

TaskRecord* XueHuaNaviteBackgroundDownloaderPlugin::PauseLocked(
    const std::string& task_id,
    std::vector<std::shared_ptr<WorkerControl>>* controls_to_cancel) {
  startup_interrupted_task_ids_.erase(task_id);
  auto it = tasks_.find(task_id);
  if (it == tasks_.end()) return nullptr;
  TaskRecord& rec = it->second;
  if (rec.status != "running" && rec.status != "queued") return &rec;

  auto stop_it = active_stop_flags_.find(task_id);
  if (stop_it != active_stop_flags_.end()) {
    stop_it->second->stopped.store(true);
    if (controls_to_cancel) {
      controls_to_cancel->push_back(stop_it->second);
    }
  }

  SyncDownloadedBytesFromDiskLocked(&rec);
  rec.status = "paused";
  rec.bytes_per_second = 0.0;
  rec.estimated_remaining_ms = -1;
  rec.active_chunk_count = 0;
  rec.updated_at_ms = NowMs();
  PersistTasksLocked();
  EmitTaskUpdate(rec);
  return &rec;
}

TaskRecord* XueHuaNaviteBackgroundDownloaderPlugin::ResumeLocked(
    const std::string& task_id) {
  startup_interrupted_task_ids_.erase(task_id);
  auto it = tasks_.find(task_id);
  if (it == tasks_.end()) return nullptr;
  TaskRecord& rec = it->second;
  if (rec.status != "paused" && rec.status != "failed") return &rec;

  SyncDownloadedBytesFromDiskLocked(&rec);
  rec.status = "queued";
  rec.error = ErrorRecord{};
  rec.active_chunk_count = 0;
  rec.updated_at_ms = NowMs();
  PersistTasksLocked();
  EmitTaskUpdate(rec);
  return &rec;
}

TaskRecord* XueHuaNaviteBackgroundDownloaderPlugin::CancelLocked(
    const std::string& task_id, bool delete_partial,
    std::vector<std::shared_ptr<WorkerControl>>* controls_to_cancel) {
  startup_interrupted_task_ids_.erase(task_id);
  auto it = tasks_.find(task_id);
  if (it == tasks_.end()) return nullptr;
  TaskRecord& rec = it->second;
  if (rec.status == "completed" || rec.status == "canceled") return &rec;

  auto stop_it = active_stop_flags_.find(task_id);
  if (stop_it != active_stop_flags_.end()) {
    if (delete_partial) {
      stop_it->second->delete_partial_on_exit.store(true);
    }
    stop_it->second->stopped.store(true);
    if (controls_to_cancel) {
      controls_to_cancel->push_back(stop_it->second);
    }
  }

  if (delete_partial) {
    std::error_code ec;
    fs::remove(fs::u8path(rec.save_path + ".part"), ec);
    DeleteSidecarFiles(rec.save_path);
    rec.downloaded_bytes = 0;
    rec.progress = 0.0;
    rec.is_multipart = false;
    rec.chunk_count = 1;
    rec.chunks.clear();
  }

  rec.status = "canceled";
  rec.bytes_per_second = 0.0;
  rec.estimated_remaining_ms = -1;
  rec.active_chunk_count = 0;
  rec.updated_at_ms = NowMs();
  PersistTasksLocked();
  EmitTaskUpdate(rec);
  return &rec;
}

TaskRecord* XueHuaNaviteBackgroundDownloaderPlugin::RetryLocked(
    const std::string& task_id,
    std::vector<std::shared_ptr<WorkerControl>>* controls_to_cancel) {
  startup_interrupted_task_ids_.erase(task_id);
  auto it = tasks_.find(task_id);
  if (it == tasks_.end()) return nullptr;
  TaskRecord& rec = it->second;

  auto stop_it = active_stop_flags_.find(task_id);
  if (stop_it != active_stop_flags_.end()) {
    stop_it->second->stopped.store(true);
    if (controls_to_cancel) {
      controls_to_cancel->push_back(stop_it->second);
    }
  }

  fs::path part_path = fs::u8path(rec.save_path + ".part");
  std::error_code ec;
  if (rec.allow_pause && fs::exists(part_path, ec)) {
    SyncDownloadedBytesFromDiskLocked(&rec);
  } else {
    fs::remove(part_path, ec);
    DeleteSidecarFiles(rec.save_path);
    rec.downloaded_bytes = 0;
    rec.progress = 0.0;
    rec.etag.clear();
    rec.last_modified.clear();
    rec.is_multipart = false;
    rec.chunk_count = 1;
    rec.chunks.clear();
  }

  rec.status = "queued";
  rec.retry_count = 0;
  rec.error = ErrorRecord{};
  rec.bytes_per_second = 0.0;
  rec.estimated_remaining_ms = -1;
  rec.active_chunk_count = 0;
  rec.updated_at_ms = NowMs();
  PersistTasksLocked();
  EmitTaskUpdate(rec);
  return &rec;
}

bool XueHuaNaviteBackgroundDownloaderPlugin::RemoveTaskLocked(
    const std::string& task_id, bool delete_file,
    std::vector<std::shared_ptr<WorkerControl>>* controls_to_cancel) {
  startup_interrupted_task_ids_.erase(task_id);
  auto stop_it = active_stop_flags_.find(task_id);
  if (stop_it != active_stop_flags_.end()) {
    stop_it->second->delete_partial_on_exit.store(true);
    stop_it->second->stopped.store(true);
    if (controls_to_cancel) {
      controls_to_cancel->push_back(stop_it->second);
    }
  }
  auto it = tasks_.find(task_id);
  if (it == tasks_.end()) return false;
  std::error_code ec;
  fs::remove(fs::u8path(it->second.save_path + ".part"), ec);
  DeleteSidecarFiles(it->second.save_path);
  if (delete_file) {
    fs::remove(fs::u8path(it->second.save_path), ec);
  }
  tasks_.erase(it);
  PersistTasksLocked();
  return true;
}

void XueHuaNaviteBackgroundDownloaderPlugin::ReapFinishedWorkersLocked() {
  for (auto it = worker_threads_.begin(); it != worker_threads_.end();) {
    if (it->finished && it->finished->load() && it->thread.joinable()) {
      it->thread.join();
      it = worker_threads_.erase(it);
    } else if (!it->thread.joinable()) {
      it = worker_threads_.erase(it);
    } else {
      ++it;
    }
  }
}

void XueHuaNaviteBackgroundDownloaderPlugin::ScheduleQueueLocked() {
  ReapFinishedWorkersLocked();
  if (shutting_down_.load()) return;
  int running_count = static_cast<int>(active_stop_flags_.size());
  int available = max_concurrent_tasks_ - running_count;
  if (available <= 0) return;

  std::vector<TaskRecord*> candidates;
  for (auto& kv : tasks_) {
    if (kv.second.status == "queued" &&
        active_stop_flags_.find(kv.first) == active_stop_flags_.end()) {
      candidates.push_back(&kv.second);
    }
  }

  std::sort(candidates.begin(), candidates.end(),
            [](const TaskRecord* a, const TaskRecord* b) {
              int pa = PriorityLevel(a->priority);
              int pb = PriorityLevel(b->priority);
              if (pa != pb) return pa > pb;
              return a->created_at_ms < b->created_at_ms;
            });

  int count = (std::min)(available, static_cast<int>(candidates.size()));
  for (int i = 0; i < count; ++i) {
    TaskRecord* rec = candidates[i];
    rec->status = "running";
    rec->updated_at_ms = NowMs();
    EmitTaskUpdate(*rec);

    auto control = std::make_shared<WorkerControl>();
    auto finished_flag = std::make_shared<std::atomic<bool>>(false);
    active_stop_flags_[rec->task_id] = control;
    std::string tid = rec->task_id;
    worker_threads_.push_back(WorkerThreadEntry{
        std::thread([this, tid, control, finished_flag]() {
          RunDownloadWorker(tid, control, finished_flag);
        }),
        finished_flag});
  }
}

void XueHuaNaviteBackgroundDownloaderPlugin::EraseActiveControlLocked(
    const std::string& task_id,
    const std::shared_ptr<WorkerControl>& control) {
  auto it = active_stop_flags_.find(task_id);
  if (it != active_stop_flags_.end() && it->second == control) {
    active_stop_flags_.erase(it);
  }
}

void XueHuaNaviteBackgroundDownloaderPlugin::RunDownloadWorker(
    std::string task_id, std::shared_ptr<WorkerControl> control,
    std::shared_ptr<std::atomic<bool>> finished_flag) {
  ScopedWorkerFinish scoped_finish{finished_flag};

  TaskRecord snapshot;
  std::string user_agent;
  int connect_timeout_ms = 15000;
  int read_timeout_ms = 30000;
  int64_t progress_update_interval_ms = 250;
  int buf_size = 64 * 1024;
  bool check_disk = true;
  int max_redirects = 10;
  MultipartConfigRecord effective_mp;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = tasks_.find(task_id);
    if (it == tasks_.end()) {
      EraseActiveControlLocked(task_id, control);
      return;
    }
    snapshot = it->second;
    user_agent = user_agent_;
    connect_timeout_ms = connect_timeout_ms_;
    read_timeout_ms = read_timeout_ms_;
    progress_update_interval_ms = progress_update_interval_ms_;
    buf_size = buffer_size_bytes_;
    check_disk = check_disk_space_;
    max_redirects = max_redirects_;
    effective_mp = snapshot.has_multipart_override ? snapshot.multipart_config
                                                   : multipart_config_;
  }

  fs::path dest_path = fs::u8path(snapshot.save_path);
  fs::path part_path = fs::u8path(snapshot.save_path + ".part");
  std::error_code ec;
  fs::create_directories(dest_path.parent_path(), ec);

  auto fail_and_exit = [&](const std::string& code, const std::string& msg,
                           int http_status, bool recoverable) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = tasks_.find(task_id);
    if (it != tasks_.end() && it->second.status == "running") {
      it->second.status = "failed";
      it->second.bytes_per_second = 0.0;
      it->second.estimated_remaining_ms = -1;
      it->second.active_chunk_count = 0;
      it->second.error = ErrorRecord{true, code, msg, http_status,
                                     http_status > 0, recoverable};
      it->second.updated_at_ms = NowMs();
      PersistTasksLocked();
      EmitTaskUpdate(it->second);
      ShowSystemNotification(it->second, enable_notifications_);
    }
    EraseActiveControlLocked(task_id, control);
    ScheduleQueueLocked();
  };

  if (fs::exists(dest_path, ec)) {
    if (snapshot.conflict_resolution == "skip") {
      int64_t sz = static_cast<int64_t>(fs::file_size(dest_path, ec));
      std::lock_guard<std::mutex> lock(state_mutex_);
      auto it = tasks_.find(task_id);
      if (it != tasks_.end() && it->second.status == "running") {
        it->second.downloaded_bytes = sz;
        it->second.total_bytes = sz;
        it->second.progress = 1.0;
        it->second.status = "completed";
        it->second.updated_at_ms = NowMs();
        it->second.completed_at_ms = it->second.updated_at_ms;
        PersistTasksLocked();
        EmitTaskUpdate(it->second);
        ShowSystemNotification(it->second, enable_notifications_);
      }
      EraseActiveControlLocked(task_id, control);
      ScheduleQueueLocked();
      return;
    } else if (snapshot.conflict_resolution == "fail") {
      fail_and_exit("file_exists", "Destination file already exists", 0, false);
      return;
    } else if (snapshot.conflict_resolution == "uniqueName") {
      std::lock_guard<std::mutex> lock(state_mutex_);
      fs::path unique = ResolveDestinationPath(
          fs::u8path(snapshot.save_directory), snapshot.file_name, "uniqueName",
          ReservedTaskPathsLocked(task_id));
      snapshot.file_name = unique.filename().u8string();
      snapshot.save_path = unique.u8string();
      dest_path = unique;
      part_path = fs::u8path(snapshot.save_path + ".part");
      auto it = tasks_.find(task_id);
      if (it != tasks_.end()) {
        it->second.file_name = snapshot.file_name;
        it->second.save_path = snapshot.save_path;
        it->second.updated_at_ms = NowMs();
        PersistTasksLocked();
      }
    }
  }

  if (check_disk && snapshot.has_expected_file_size &&
      snapshot.expected_file_size > 0) {
    int64_t existing =
        fs::exists(part_path, ec)
            ? static_cast<int64_t>(fs::file_size(part_path, ec))
            : 0;
    int64_t required = (std::max<int64_t>)(0, snapshot.expected_file_size - existing);
    if (!HasEnoughDiskSpace(snapshot.save_directory, required)) {
      fail_and_exit("insufficient_storage", "Insufficient disk space", 0, false);
      return;
    }
  }

  std::wstring wide_url = Utf8ToWide(snapshot.url);
  URL_COMPONENTS url_comp{};
  url_comp.dwStructSize = sizeof(url_comp);
  wchar_t host_buf[256] = {0};
  wchar_t path_buf[2048] = {0};
  url_comp.lpszHostName = host_buf;
  url_comp.dwHostNameLength = _countof(host_buf);
  url_comp.lpszUrlPath = path_buf;
  url_comp.dwUrlPathLength = _countof(path_buf);

  if (!WinHttpCrackUrl(wide_url.c_str(), static_cast<DWORD>(wide_url.size()), 0,
                       &url_comp)) {
    fail_and_exit("invalid_url", "Invalid URL format", 0, false);
    return;
  }

  auto open_request = [&](HINTERNET /*hSession*/, HINTERNET hConnect,
                          const std::string& verb,
                          const std::map<std::string, std::string>& extra_hdrs,
                          const std::string& body) -> HINTERNET {
    DWORD flags =
        (url_comp.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(
        hConnect, Utf8ToWide(verb).c_str(), path_buf, nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) return nullptr;

    if (max_redirects == 0) {
      DWORD opt = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
      WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &opt, sizeof(opt));
    } else {
      DWORD max_r = static_cast<DWORD>(max_redirects);
      WinHttpSetOption(hReq, WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &max_r,
                       sizeof(max_r));
    }

    for (const auto& kv : snapshot.headers) {
      std::wstring line = Utf8ToWide(kv.first + ": " + kv.second);
      WinHttpAddRequestHeaders(
          hReq, line.c_str(), static_cast<DWORD>(-1L),
          WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    for (const auto& kv : extra_hdrs) {
      std::wstring line = Utf8ToWide(kv.first + ": " + kv.second);
      WinHttpAddRequestHeaders(
          hReq, line.c_str(), static_cast<DWORD>(-1L),
          WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    // 在用户头之后强制设置 Accept-Encoding: identity，避免服务端压缩破坏字节范围偏移
    WinHttpAddRequestHeaders(
        hReq, L"Accept-Encoding: identity", static_cast<DWORD>(-1L),
        WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    if (!control->AttachRequest(hReq)) {
      WinHttpCloseHandle(hReq);
      return nullptr;
    }
    BOOL sent = WinHttpSendRequest(
        hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        body.empty() ? WINHTTP_NO_REQUEST_DATA
                     : const_cast<char*>(body.data()),
        static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0);
    if (!sent || !WinHttpReceiveResponse(hReq, nullptr)) {
      control->DetachAndCloseRequest(hReq);
      return nullptr;
    }
    return hReq;
  };

  auto task_limiter =
      (snapshot.has_max_bytes_per_second && snapshot.max_bytes_per_second > 0)
          ? std::make_unique<BandwidthLimiter>(snapshot.max_bytes_per_second)
          : nullptr;

  bool completed_ok = false;
  std::string err_code = "network_error";
  std::string err_msg = "WinHTTP transfer failed";
  int err_http_status = 0;
  bool err_recoverable = true;

  HINTERNET hSession = nullptr;
  HINTERNET hConnect = nullptr;
  if (!control->stopped.load() && !shutting_down_.load()) {
    hSession = WinHttpOpen(Utf8ToWide(user_agent).c_str(),
                           WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                           WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (hSession) {
      WinHttpSetTimeouts(hSession, connect_timeout_ms, connect_timeout_ms,
                         read_timeout_ms, read_timeout_ms);
      hConnect = WinHttpConnect(hSession, host_buf, url_comp.nPort, 0);
    }
  }

  // 单流执行器（支持直接复用 200 OK 探测句柄、清理残留 .part.meta 与 416 自动重置）/ Single-stream executor
  auto run_single_stream = [&](HINTERNET reused_req,
                               bool holds_permit) -> bool {
    for (int single_try = 0; single_try < 2; ++single_try) {
      bool permit = (single_try == 0) ? holds_permit : false;
      HINTERNET hReq = (single_try == 0) ? reused_req : nullptr;
      int64_t existing_offset = 0;
      if (!hReq) {
        if (!connection_pool_.Acquire(control, shutting_down_)) return false;
        permit = true;
        fs::path meta_path = fs::u8path(snapshot.save_path + ".part.meta");
        if (fs::exists(meta_path, ec)) {
          // 存在 .part.meta 说明 .part 为分片预分配稀疏文件，单流必须删除后从 0 开始
          fs::remove(part_path, ec);
          DeleteSidecarFiles(snapshot.save_path);
        } else if (snapshot.allow_pause && fs::exists(part_path, ec)) {
          existing_offset = static_cast<int64_t>(fs::file_size(part_path, ec));
        }
        std::map<std::string, std::string> extra;
        if (existing_offset > 0) {
          extra["Range"] = "bytes=" + std::to_string(existing_offset) + "-";
          const std::string validator =
              DownloadFileHelper::SelectIfRangeValidator(
                  snapshot.etag, snapshot.last_modified);
          if (!validator.empty()) extra["If-Range"] = validator;
        }
        hReq = open_request(hSession, hConnect, snapshot.method, extra,
                            snapshot.post_body);
      } else {
        DeleteSidecarFiles(snapshot.save_path);
      }
      if (!hReq) {
        if (permit) connection_pool_.Release();
        return false;
      }

      DWORD status = 0;
      DWORD sz = sizeof(status);
      WinHttpQueryHeaders(
          hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
          WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
      int status_code = static_cast<int>(status);
      if (status_code == 416 && existing_offset > 0 && single_try == 0) {
        control->DetachAndCloseRequest(hReq);
        if (permit) connection_pool_.Release();
        fs::remove(part_path, ec);
        DeleteSidecarFiles(snapshot.save_path);
        continue;
      }
      bool ok = false;

    if (status_code >= 200 && status_code < 300) {
      bool is_partial = (status_code == 206 && existing_offset > 0);
      wchar_t cl_buf[64] = {0};
      DWORD cl_len = sizeof(cl_buf);
      int64_t content_len = -1;
      if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_LENGTH,
                              WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_len,
                              WINHTTP_NO_HEADER_INDEX)) {
        content_len = _wtoi64(cl_buf);
      }
      int64_t total_bytes =
          (content_len > 0)
              ? (is_partial ? existing_offset + content_len : content_len)
              : -1;
      if (check_disk && total_bytes > 0) {
        int64_t cur_sz =
            (is_partial && fs::exists(part_path, ec))
                ? static_cast<int64_t>(fs::file_size(part_path, ec))
                : 0;
        if (!HasEnoughDiskSpace(snapshot.save_directory,
                                (std::max<int64_t>)(0, total_bytes - cur_sz))) {
          err_code = "insufficient_storage";
          err_msg = "Insufficient disk space";
          err_recoverable = false;
          control->DetachAndCloseRequest(hReq);
          if (permit) connection_pool_.Release();
          return false;
        }
      }

      std::ofstream ofs(
          part_path,
          std::ios::binary | (is_partial ? std::ios::app : std::ios::trunc));
      int64_t current_bytes = is_partial ? existing_offset : 0;
      int64_t last_emit_ms = NowMs();
      int64_t last_emit_bytes = current_bytes;
      double smoothed_speed = 0.0;
      std::vector<char> buffer(buf_size);
      bool io_ok = ofs.is_open();

      while (io_ok && !control->stopped.load() && !shutting_down_.load()) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0) break;
        DWORD to_read =
            (std::min<DWORD>)(avail, static_cast<DWORD>(buffer.size()));
        DWORD bytes_read = 0;
        if (!WinHttpReadData(hReq, buffer.data(), to_read, &bytes_read) ||
            bytes_read == 0) {
          break;
        }
        ofs.write(buffer.data(), bytes_read);
        current_bytes += bytes_read;
        global_bandwidth_limiter_.Consume(bytes_read, control, shutting_down_);
        if (task_limiter) {
          task_limiter->Consume(bytes_read, control, shutting_down_);
        }

        int64_t now = NowMs();
        int64_t elapsed = now - last_emit_ms;
        if (elapsed >= progress_update_interval_ms) {
          int64_t delta = current_bytes - last_emit_bytes;
          double inst = elapsed > 0 ? (static_cast<double>(delta) * 1000.0 /
                                       elapsed)
                                    : 0.0;
          smoothed_speed = smoothed_speed <= 0.0
                               ? inst
                               : (smoothed_speed * 0.65 + inst * 0.35);
          std::lock_guard<std::mutex> lock(state_mutex_);
          auto it = tasks_.find(task_id);
          if (it != tasks_.end() && it->second.status == "running") {
            it->second.is_multipart = false;
            it->second.chunk_count = 1;
            it->second.active_chunk_count = 1;
            it->second.chunks.clear();
            it->second.downloaded_bytes = current_bytes;
            it->second.total_bytes = total_bytes;
            it->second.progress =
                total_bytes > 0
                    ? std::clamp(static_cast<double>(current_bytes) /
                                     static_cast<double>(total_bytes),
                                 0.0, 1.0)
                    : -1.0;
            it->second.bytes_per_second = smoothed_speed;
            it->second.estimated_remaining_ms =
                (total_bytes > current_bytes && smoothed_speed > 1.0)
                    ? static_cast<int64_t>((total_bytes - current_bytes) *
                                           1000.0 / smoothed_speed)
                    : -1;
            it->second.updated_at_ms = now;
            EmitTaskUpdate(it->second);
          }
          last_emit_ms = now;
          last_emit_bytes = current_bytes;
        }
      }
      ofs.close();
      if (!control->stopped.load() && !shutting_down_.load() && io_ok) {
        ok = true;
      }
    } else {
      err_code = "http_error";
      err_msg = "HTTP status " + std::to_string(status_code);
      err_http_status = status_code;
      err_recoverable =
          (status_code == 408 || status_code == 429 ||
           (status_code >= 500 && status_code <= 599));
    }

      control->DetachAndCloseRequest(hReq);
      if (permit) connection_pool_.Release();
      return ok;
    }
    return false;
  };

  // 多线程分片执行器 / Parallel multipart executor
  auto run_multipart_state = [&](SidecarMetadata state,
                                 bool allow_reset) -> bool {
    if (check_disk && state.total_bytes > 0) {
      int64_t existing =
          fs::exists(part_path, ec)
              ? static_cast<int64_t>(fs::file_size(part_path, ec))
              : 0;
      int64_t required = (std::max<int64_t>)(0, state.total_bytes - existing);
      if (!HasEnoughDiskSpace(snapshot.save_directory, required)) {
        err_code = "insufficient_storage";
        err_msg = "Insufficient disk space";
        err_recoverable = false;
        return false;
      }
    }

    if (effective_mp.preallocate_file &&
        (!fs::exists(part_path, ec) ||
         static_cast<int64_t>(fs::file_size(part_path, ec)) <
             state.total_bytes)) {
      if (!PreallocateWindowsFile(part_path, state.total_bytes)) {
        err_code = "disk_error";
        err_msg = "Failed to preallocate partial file";
        err_recoverable = false;
        return false;
      }
    } else if (!fs::exists(part_path, ec)) {
      HANDLE hInit = ::CreateFileW(part_path.c_str(), GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (hInit == INVALID_HANDLE_VALUE) {
        err_code = "disk_error";
        err_msg = "Failed to create partial file";
        err_recoverable = false;
        return false;
      }
      ::CloseHandle(hInit);
    }

    std::deque<int> pending_indices;
    int64_t initial_downloaded = 0;
    for (auto& c : state.chunks) {
      initial_downloaded += c.downloaded_bytes;
      if (!c.IsCompleted()) {
        if (c.status == "running" || c.status == "failed") c.status = "pending";
        pending_indices.push_back(c.index);
      }
    }

    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      auto it = tasks_.find(task_id);
      if (it != tasks_.end()) {
        it->second.is_multipart = true;
        it->second.chunk_count = static_cast<int>(state.chunks.size());
        it->second.total_bytes = state.total_bytes;
        it->second.downloaded_bytes = initial_downloaded;
        it->second.progress =
            state.total_bytes > 0
                ? std::clamp(static_cast<double>(initial_downloaded) /
                                 static_cast<double>(state.total_bytes),
                             0.0, 1.0)
                : 0.0;
        it->second.etag = state.etag;
        it->second.last_modified = state.last_modified;
        it->second.chunks = state.chunks;
        EmitTaskUpdate(it->second);
      }
    }
    WriteSidecarMetadata(snapshot.save_path, state);
    if (pending_indices.empty()) return true;

    std::mutex mp_mutex;
    std::atomic<int64_t> total_downloaded{initial_downloaded};
    std::atomic<int> active_chunks{0};
    std::atomic<bool> abort_mp{false};
    std::atomic<bool> remote_changed{false};
    std::string mp_err_code;
    std::string mp_err_msg;
    int mp_err_http = 0;
    bool mp_err_rec = true;
    int64_t last_emit_ms = NowMs();
    int64_t last_emit_bytes = initial_downloaded;
    int64_t last_meta_ms = NowMs();
    int64_t last_meta_bytes = initial_downloaded;
    double smoothed_speed = 0.0;

    int worker_count = (std::min)(effective_mp.threads_per_task,
                                  static_cast<int>(pending_indices.size()));
    std::vector<std::thread> chunk_threads;
    chunk_threads.reserve(worker_count);

    for (int w = 0; w < worker_count; ++w) {
      chunk_threads.emplace_back([&]() {
        while (!control->stopped.load() && !shutting_down_.load() &&
               !abort_mp.load()) {
          int chunk_idx = -1;
          {
            std::lock_guard<std::mutex> lk(mp_mutex);
            if (pending_indices.empty()) break;
            chunk_idx = pending_indices.front();
            pending_indices.pop_front();
            state.chunks[chunk_idx].status = "running";
          }

          active_chunks.fetch_add(1);
          ChunkRecord& chunk = state.chunks[chunk_idx];
          const int64_t chunk_total = chunk.TotalBytes();
          int chunk_attempt = 0;
          bool chunk_done = false;

          HANDLE hChunkFile = ::CreateFileW(
              part_path.c_str(), GENERIC_READ | GENERIC_WRITE,
              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
              FILE_ATTRIBUTE_NORMAL, nullptr);

          int64_t local_chunk_dl = 0;
          {
            std::lock_guard<std::mutex> lk(mp_mutex);
            local_chunk_dl = chunk.downloaded_bytes;
          }

          while (hChunkFile != INVALID_HANDLE_VALUE && !control->stopped.load() &&
                 !shutting_down_.load() && !abort_mp.load()) {
            if (local_chunk_dl >= chunk_total) {
              chunk_done = true;
              break;
            }
            if (!connection_pool_.Acquire(control, shutting_down_, &abort_mp)) {
              break;
            }

            const int64_t range_start = chunk.start_byte + local_chunk_dl;
            std::map<std::string, std::string> extra;
            extra["Range"] = "bytes=" + std::to_string(range_start) + "-" +
                             std::to_string(chunk.end_byte);
            if (effective_mp.validate_range_consistency) {
              const std::string validator =
                  DownloadFileHelper::SelectIfRangeValidator(
                      state.etag, state.last_modified);
              if (!validator.empty()) extra["If-Range"] = validator;
            }

            HINTERNET hReq = open_request(hSession, hConnect, "GET", extra, "");
            bool retry_chunk = false;
            std::string c_err = "network_error";
            std::string c_msg = "Chunk download failed";
            int c_http = 0;
            bool c_rec = true;

            if (hReq) {
              DWORD st = 0;
              DWORD sz = sizeof(st);
              WinHttpQueryHeaders(
                  hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                  WINHTTP_HEADER_NAME_BY_INDEX, &st, &sz,
                  WINHTTP_NO_HEADER_INDEX);
              int code = static_cast<int>(st);
              if (code == 200 ||
                  (code == 416 && effective_mp.validate_range_consistency)) {
                remote_changed.store(true);
                abort_mp.store(true);
                control->DisconnectAllRequests();
              } else if (code != 206) {
                c_http = code;
                c_err = "http_error";
                c_msg = "Chunk HTTP " + std::to_string(code);
                c_rec = (code == 408 || code == 429 || (code >= 500 && code <= 599));
                retry_chunk = c_rec;
              } else {
                bool validator_ok = true;
                std::string cr = QueryWinHttpHeader(hReq, L"Content-Range");
                int64_t cr_start = -1;
                int64_t cr_end = -1;
                int64_t cr_total = -1;
                if (!ParseContentRange(cr, &cr_start, &cr_end, &cr_total) ||
                    cr_start != range_start ||
                    (cr_total > 0 && cr_total != state.total_bytes)) {
                  validator_ok = false;
                }
                if (validator_ok && effective_mp.validate_range_consistency) {
                  std::string got_etag = QueryWinHttpHeader(hReq, L"ETag");
                  std::string got_lm = QueryWinHttpHeader(hReq, L"Last-Modified");
                  if (!state.etag.empty() && !got_etag.empty() &&
                      got_etag != state.etag) {
                    validator_ok = false;
                  } else if (state.etag.empty() && !state.last_modified.empty() &&
                             !got_lm.empty() && got_lm != state.last_modified) {
                    validator_ok = false;
                  }
                }
                if (!validator_ok) {
                  remote_changed.store(true);
                  abort_mp.store(true);
                  control->DisconnectAllRequests();
                } else {
                  LARGE_INTEGER pos{};
                  pos.QuadPart = range_start;
                  ::SetFilePointerEx(hChunkFile, pos, nullptr, FILE_BEGIN);
                  std::vector<char> buf(buf_size);
                  while (!control->stopped.load() && !shutting_down_.load() &&
                         !abort_mp.load()) {
                    int64_t rem = chunk_total - local_chunk_dl;
                    if (rem <= 0) break;
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0) {
                      break;
                    }
                    DWORD to_read = static_cast<DWORD>(
                        (std::min<int64_t>)(avail,
                                            (std::min<int64_t>)(buf.size(), rem)));
                    DWORD rd = 0;
                    if (!WinHttpReadData(hReq, buf.data(), to_read, &rd) ||
                        rd == 0) {
                      break;
                    }
                    DWORD written = 0;
                    if (!::WriteFile(hChunkFile, buf.data(), rd, &written,
                                     nullptr) ||
                        written != rd) {
                      c_err = "disk_error";
                      c_msg = "WriteFile failed on chunk";
                      c_rec = false;
                      retry_chunk = false;
                      break;
                    }
                    local_chunk_dl += rd;
                    int64_t tot_now = total_downloaded.fetch_add(rd) + rd;
                    global_bandwidth_limiter_.Consume(rd, control, shutting_down_,
                                                      &abort_mp);
                    if (task_limiter) {
                      task_limiter->Consume(rd, control, shutting_down_,
                                            &abort_mp);
                    }

                    int64_t now = NowMs();
                    bool do_emit = false;
                    bool do_meta = false;
                    std::vector<ChunkRecord> snap_chunks;
                    double speed_snap = 0.0;
                    {
                      std::lock_guard<std::mutex> lk(mp_mutex);
                      chunk.downloaded_bytes = local_chunk_dl;
                      int64_t elapsed = now - last_emit_ms;
                      if (elapsed >= progress_update_interval_ms) {
                        int64_t delta = tot_now - last_emit_bytes;
                        double inst = elapsed > 0
                                          ? (static_cast<double>(delta) * 1000.0 /
                                             elapsed)
                                          : 0.0;
                        smoothed_speed =
                            smoothed_speed <= 0.0
                                ? inst
                                : (smoothed_speed * 0.65 + inst * 0.35);
                        speed_snap = smoothed_speed;
                        last_emit_ms = now;
                        last_emit_bytes = tot_now;
                        snap_chunks = state.chunks;
                        do_emit = true;
                      }
                      if (!control->delete_partial_on_exit.load() &&
                          (now - last_meta_ms >= 1000 ||
                           tot_now - last_meta_bytes >= 512 * 1024)) {
                        last_meta_ms = now;
                        last_meta_bytes = tot_now;
                        do_meta = true;
                      }
                    }
                    if (do_meta && !control->delete_partial_on_exit.load()) {
                      std::lock_guard<std::mutex> lk(mp_mutex);
                      if (!control->delete_partial_on_exit.load()) {
                        WriteSidecarMetadata(snapshot.save_path, state);
                      }
                    }
                    if (do_emit) {
                      std::lock_guard<std::mutex> lock(state_mutex_);
                      auto it = tasks_.find(task_id);
                      if (it != tasks_.end() && it->second.status == "running") {
                        it->second.downloaded_bytes = tot_now;
                        it->second.progress =
                            state.total_bytes > 0
                                ? std::clamp(
                                      static_cast<double>(tot_now) /
                                          static_cast<double>(state.total_bytes),
                                      0.0, 1.0)
                                : -1.0;
                        it->second.bytes_per_second = speed_snap;
                        it->second.estimated_remaining_ms =
                            (state.total_bytes > tot_now && speed_snap > 1.0)
                                ? static_cast<int64_t>(
                                      (state.total_bytes - tot_now) * 1000.0 /
                                      speed_snap)
                                : -1;
                        it->second.active_chunk_count = active_chunks.load();
                        it->second.chunks = snap_chunks;
                        it->second.updated_at_ms = now;
                        EmitTaskUpdate(it->second);
                      }
                    }
                  }
                  if (local_chunk_dl >= chunk_total) {
                    chunk_done = true;
                  } else if (!control->stopped.load() && !shutting_down_.load() &&
                             !abort_mp.load() && c_err != "disk_error") {
                    retry_chunk = true;
                    c_err = "network_error";
                    c_msg = "Premature EOF on chunk";
                  }
                }
              }
              control->DetachAndCloseRequest(hReq);
            } else {
              retry_chunk = true;
            }
            connection_pool_.Release();

            if (chunk_done || remote_changed.load() || control->stopped.load() ||
                shutting_down_.load() || abort_mp.load()) {
              break;
            }
            if (retry_chunk && chunk_attempt < effective_mp.chunk_max_retries) {
              ++chunk_attempt;
              {
                std::lock_guard<std::mutex> lk(mp_mutex);
                chunk.retry_count = chunk_attempt;
              }
              int64_t delay_ms = (std::min)(
                  effective_mp.retry_max_delay_ms,
                  effective_mp.retry_base_delay_ms *
                      (1LL << (std::min)(chunk_attempt - 1, 10)));
              SleepInterruptibly(delay_ms, control->stopped, shutting_down_,
                                 &abort_mp);
            } else {
              std::lock_guard<std::mutex> lk(mp_mutex);
              if (mp_err_code.empty()) {
                mp_err_code = c_err;
                mp_err_msg = c_msg;
                mp_err_http = c_http;
                mp_err_rec = c_rec;
              }
              abort_mp.store(true);
              control->DisconnectAllRequests();
              break;
            }
          }

          if (hChunkFile != INVALID_HANDLE_VALUE) {
            ::CloseHandle(hChunkFile);
          }
          active_chunks.fetch_sub(1);
          {
            std::lock_guard<std::mutex> lk(mp_mutex);
            chunk.downloaded_bytes = local_chunk_dl;
            if (chunk_done) {
              chunk.status = "completed";
            } else if (control->stopped.load() || shutting_down_.load()) {
              chunk.status = "paused";
            } else {
              chunk.status = "failed";
            }
            if (!control->delete_partial_on_exit.load() &&
                !remote_changed.load()) {
              WriteSidecarMetadata(snapshot.save_path, state);
            }
          }
        }
      });
    }

    // 必须 join 全部分片线程且全部 HANDLE 已关闭后才允许后续重命名或删除
    for (auto& t : chunk_threads) {
      if (t.joinable()) t.join();
    }

    if (control->stopped.load() || shutting_down_.load()) {
      if (control->delete_partial_on_exit.load()) {
        fs::remove(part_path, ec);
        DeleteSidecarFiles(snapshot.save_path);
      } else {
        WriteSidecarMetadata(snapshot.save_path, state);
        TaskRecord paused_snapshot;
        bool should_emit_paused = false;
        {
          std::lock_guard<std::mutex> lock(state_mutex_);
          auto it = tasks_.find(task_id);
          if (it != tasks_.end() && it->second.status == "paused") {
            int64_t sum_downloaded = 0;
            for (auto& chunk : state.chunks) {
              if (chunk.status == "running") {
                chunk.status = "paused";
              }
              sum_downloaded += chunk.downloaded_bytes;
            }
            it->second.chunks = state.chunks;
            it->second.chunk_count = static_cast<int>(state.chunks.size());
            it->second.active_chunk_count = 0;
            it->second.downloaded_bytes = sum_downloaded;
            if (it->second.total_bytes > 0) {
              it->second.progress = (std::min)(
                  1.0, static_cast<double>(sum_downloaded) /
                           static_cast<double>(it->second.total_bytes));
            }
            it->second.updated_at_ms = NowMs();
            PersistTasksLocked();
            paused_snapshot = it->second;
            should_emit_paused = true;
          }
        }
        if (should_emit_paused) {
          EmitTaskUpdate(paused_snapshot);
        }
      }
      return false;
    }
    if (remote_changed.load()) {
      fs::remove(part_path, ec);
      DeleteSidecarFiles(snapshot.save_path);
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto it = tasks_.find(task_id);
        if (it != tasks_.end()) {
          it->second.is_multipart = false;
          it->second.chunk_count = 1;
          it->second.active_chunk_count = 0;
          it->second.chunks.clear();
          it->second.etag.clear();
          it->second.last_modified.clear();
          it->second.downloaded_bytes = 0;
          it->second.progress = 0.0;
        }
      }
      if (allow_reset) {
        return run_single_stream(nullptr, false);
      }
      err_code = "etag_mismatch";
      err_msg = "Remote file changed during multipart download";
      err_recoverable = false;
      return false;
    }
    if (!mp_err_code.empty()) {
      err_code = mp_err_code;
      err_msg = mp_err_msg;
      err_http_status = mp_err_http;
      err_recoverable = mp_err_rec;
      return false;
    }
    return true;
  };

  if (hConnect && !control->stopped.load() && !shutting_down_.load()) {
    const bool can_multipart =
        effective_mp.enabled && effective_mp.threads_per_task > 1 &&
        (snapshot.method == "GET" || snapshot.method == "get");
    const int64_t task_retry_base =
        snapshot.has_retry_base_delay_ms ? snapshot.retry_base_delay_ms
                                         : effective_mp.retry_base_delay_ms;

    for (int attempt = 0; attempt <= snapshot.max_retries &&
                          !control->stopped.load() && !shutting_down_.load();
         ++attempt) {
      err_code = "network_error";
      err_msg = "WinHTTP transfer failed";
      err_http_status = 0;
      err_recoverable = true;
      completed_ok = false;

      if (!can_multipart) {
        completed_ok = run_single_stream(nullptr, false);
      } else {
        SidecarMetadata resumed;
        if (snapshot.allow_pause && fs::exists(part_path, ec) &&
            ReadSidecarMetadata(snapshot.save_path, &resumed) &&
            resumed.IsValidFor(snapshot.url)) {
          completed_ok = run_multipart_state(std::move(resumed), true);
        } else {
          // 执行探测 / Probe remote server
          bool use_mp = false;
          int64_t probed_total = -1;
          std::string probed_etag;
          std::string probed_lm;
          bool probe_failed_hard = false;
          HINTERNET reusable_200 = nullptr;
          bool reusable_holds_permit = false;

          if (effective_mp.probe_strategy == "headFirst" ||
              effective_mp.probe_strategy == "headOnly") {
            if (connection_pool_.Acquire(control, shutting_down_)) {
              HINTERNET hHead = open_request(hSession, hConnect, "HEAD", {}, "");
              if (hHead) {
                DWORD st = 0;
                DWORD sz = sizeof(st);
                WinHttpQueryHeaders(
                    hHead, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX, &st, &sz,
                    WINHTTP_NO_HEADER_INDEX);
                int code = static_cast<int>(st);
                if (code >= 200 && code < 300) {
                  std::string ar =
                      AsciiLower(QueryWinHttpHeader(hHead, L"Accept-Ranges"));
                  wchar_t cl_buf[64] = {0};
                  DWORD cl_len = sizeof(cl_buf);
                  int64_t cl = -1;
                  if (WinHttpQueryHeaders(hHead, WINHTTP_QUERY_CONTENT_LENGTH,
                                          WINHTTP_HEADER_NAME_BY_INDEX, cl_buf,
                                          &cl_len, WINHTTP_NO_HEADER_INDEX)) {
                    cl = _wtoi64(cl_buf);
                  }
                  if (ar.find("bytes") != std::string::npos && cl > 0) {
                    probed_total = cl;
                    probed_etag = QueryWinHttpHeader(hHead, L"ETag");
                    probed_lm = QueryWinHttpHeader(hHead, L"Last-Modified");
                    use_mp = true;
                  }
                }
                control->DetachAndCloseRequest(hHead);
              }
              connection_pool_.Release();
            }
            if (!use_mp && effective_mp.probe_strategy == "headOnly" &&
                !effective_mp.fallback_to_single_stream) {
              probe_failed_hard = true;
              err_code = "multipart_not_supported";
              err_msg = "Server HEAD probe does not support multipart ranges";
              err_recoverable = false;
            }
          }

          if (!use_mp && !probe_failed_hard &&
              effective_mp.probe_strategy != "headOnly") {
            if (connection_pool_.Acquire(control, shutting_down_)) {
              HINTERNET hProbe = open_request(
                  hSession, hConnect, "GET", {{"Range", "bytes=0-0"}}, "");
              bool handoff = false;
              if (hProbe) {
                DWORD st = 0;
                DWORD sz = sizeof(st);
                WinHttpQueryHeaders(
                    hProbe, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX, &st, &sz,
                    WINHTTP_NO_HEADER_INDEX);
                int code = static_cast<int>(st);
                if (code == 206) {
                  std::string cr = QueryWinHttpHeader(hProbe, L"Content-Range");
                  probed_total = ParseTotalFromContentRange(cr);
                  probed_etag = QueryWinHttpHeader(hProbe, L"ETag");
                  probed_lm = QueryWinHttpHeader(hProbe, L"Last-Modified");
                  if (probed_total > 0) {
                    use_mp = true;
                  } else if (!effective_mp.fallback_to_single_stream) {
                    probe_failed_hard = true;
                    err_code = "multipart_not_supported";
                    err_msg = "Server returned 206 without known total size";
                    err_recoverable = false;
                  }
                } else if (code == 200) {
                  if (!effective_mp.fallback_to_single_stream) {
                    probe_failed_hard = true;
                    err_code = "multipart_not_supported";
                    err_msg = "Server ignored Range header and returned 200";
                    err_recoverable = false;
                  } else {
                    reusable_200 = hProbe;
                    reusable_holds_permit = true;
                    handoff = true;
                  }
                } else if (code != 416) {
                  probe_failed_hard = true;
                  err_code = "http_error";
                  err_msg = "HTTP status " + std::to_string(code);
                  err_http_status = code;
                  err_recoverable =
                      (code == 408 || code == 429 || (code >= 500 && code <= 599));
                } else if (!effective_mp.fallback_to_single_stream) {
                  probe_failed_hard = true;
                  err_code = "multipart_not_supported";
                  err_msg = "HTTP 416 Range Not Satisfiable";
                  err_http_status = 416;
                  err_recoverable = false;
                }
                if (!handoff) control->DetachAndCloseRequest(hProbe);
              }
              if (!handoff) connection_pool_.Release();
            }
          }

          if (probe_failed_hard) {
            completed_ok = false;
          } else if (reusable_200) {
            completed_ok = run_single_stream(reusable_200, reusable_holds_permit);
          } else if (use_mp && probed_total >= effective_mp.min_file_size_bytes) {
            auto planned = PlanChunks(probed_total, effective_mp);
            if (planned.size() >= 2) {
              SidecarMetadata state;
              state.version = 1;
              state.url = snapshot.url;
              state.total_bytes = probed_total;
              state.etag = probed_etag;
              state.last_modified = probed_lm;
              state.chunks = std::move(planned);
              completed_ok = run_multipart_state(std::move(state), true);
            } else {
              completed_ok = run_single_stream(nullptr, false);
            }
          } else {
            completed_ok = run_single_stream(nullptr, false);
          }
        }
      }

      if (completed_ok || !err_recoverable || attempt >= snapshot.max_retries ||
          control->stopped.load() || shutting_down_.load()) {
        break;
      }
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto it = tasks_.find(task_id);
        if (it != tasks_.end() && it->second.status == "running") {
          it->second.retry_count = attempt + 1;
          it->second.updated_at_ms = NowMs();
          EmitTaskUpdate(it->second);
        }
      }
      int64_t delay_ms = (std::min)(
          effective_mp.retry_max_delay_ms,
          task_retry_base * (1LL << (std::min)(attempt, 10)));
      SleepInterruptibly(delay_ms, control->stopped, shutting_down_);
    }
  }

  control->DisconnectAllRequests();
  if (hConnect) WinHttpCloseHandle(hConnect);
  if (hSession) WinHttpCloseHandle(hSession);

  if (control->stopped.load() || shutting_down_.load()) {
    if (control->delete_partial_on_exit.load()) {
      fs::remove(part_path, ec);
      DeleteSidecarFiles(snapshot.save_path);
    }
    std::lock_guard<std::mutex> lock(state_mutex_);
    EraseActiveControlLocked(task_id, control);
    ScheduleQueueLocked();
    return;
  }

  if (completed_ok) {
    if (snapshot.has_expected_file_size && snapshot.expected_file_size > 0) {
      int64_t actual =
          fs::exists(part_path, ec)
              ? static_cast<int64_t>(fs::file_size(part_path, ec))
              : 0;
      if (actual != snapshot.expected_file_size) {
        fs::remove(part_path, ec);
        DeleteSidecarFiles(snapshot.save_path);
        fail_and_exit("size_mismatch", "Downloaded file size mismatch", 0, false);
        return;
      }
    }

    std::string computed_hash;
    if (!snapshot.expected_checksum.empty()) {
      computed_hash =
          ComputeFileChecksum(part_path, snapshot.checksum_algorithm);
      std::string exp_lower = AsciiLower(snapshot.expected_checksum);
      if (computed_hash != exp_lower) {
        fs::remove(part_path, ec);
        DeleteSidecarFiles(snapshot.save_path);
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto it = tasks_.find(task_id);
        if (it != tasks_.end() && it->second.status == "running") {
          it->second.status = "failed";
          it->second.computed_checksum = computed_hash;
          it->second.active_chunk_count = 0;
          it->second.error = ErrorRecord{
              true, "checksum_mismatch",
              "Checksum mismatch: got " + computed_hash, 0, false, false};
          it->second.updated_at_ms = NowMs();
          PersistTasksLocked();
          EmitTaskUpdate(it->second);
          ShowSystemNotification(it->second, enable_notifications_);
        }
        EraseActiveControlLocked(task_id, control);
        ScheduleQueueLocked();
        return;
      }
    }

    bool moved = ::MoveFileExW(part_path.c_str(), dest_path.c_str(),
                               MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!moved) {
      std::error_code rm_ec;
      fs::remove(dest_path, rm_ec);
      std::error_code rn_ec;
      fs::rename(part_path, dest_path, rn_ec);
      moved = !rn_ec;
    }
    if (!moved) {
      fail_and_exit("storage_error", "Failed to move completed file into place",
                    0, false);
      return;
    }
    DeleteSidecarFiles(snapshot.save_path);

    int64_t final_size =
        fs::exists(dest_path, ec)
            ? static_cast<int64_t>(fs::file_size(dest_path, ec))
            : 0;

    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = tasks_.find(task_id);
    if (it != tasks_.end() && it->second.status == "running") {
      it->second.downloaded_bytes = final_size;
      if (it->second.total_bytes <= 0) it->second.total_bytes = final_size;
      it->second.progress = 1.0;
      it->second.bytes_per_second = 0.0;
      it->second.estimated_remaining_ms = 0;
      it->second.active_chunk_count = 0;
      for (auto& c : it->second.chunks) {
        c.downloaded_bytes = c.TotalBytes();
        c.status = "completed";
      }
      it->second.computed_checksum = computed_hash;
      it->second.status = "completed";
      it->second.error = ErrorRecord{};
      it->second.updated_at_ms = NowMs();
      it->second.completed_at_ms = it->second.updated_at_ms;
      PersistTasksLocked();
      EmitTaskUpdate(it->second);
      ShowSystemNotification(it->second, enable_notifications_);
    }
    EraseActiveControlLocked(task_id, control);
    ScheduleQueueLocked();
  } else {
    fail_and_exit(err_code, err_msg, err_http_status, err_recoverable);
  }
}

void XueHuaNaviteBackgroundDownloaderPlugin::StartEventDispatcher() {
  WNDCLASSW window_class{};
  window_class.lpfnWndProc =
      &XueHuaNaviteBackgroundDownloaderPlugin::EventDispatcherWndProc;
  window_class.hInstance = ::GetModuleHandleW(nullptr);
  window_class.lpszClassName = kEventWindowClassName;
  ::RegisterClassW(&window_class);

  HWND hwnd = ::CreateWindowExW(
      0, kEventWindowClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
      window_class.hInstance, this);
  if (hwnd == nullptr) {
    ::OutputDebugStringW(
        L"XueHua downloader: event dispatcher window was not created\n");
    return;
  }
  ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  std::lock_guard<std::mutex> lock(event_queue_mutex_);
  event_hwnd_ = hwnd;
  dispatcher_alive_ = true;
}

void XueHuaNaviteBackgroundDownloaderPlugin::StopEventDispatcher() {
  HWND hwnd = nullptr;
  {
    std::lock_guard<std::mutex> lock(event_queue_mutex_);
    dispatcher_alive_ = false;
    hwnd = event_hwnd_;
    event_hwnd_ = nullptr;
    pending_events_.clear();
    pending_notifications_.clear();
    event_dispatch_posted_ = false;
    notification_dispatch_posted_ = false;
  }
  if (hwnd != nullptr) {
    CleanupTrayIcon(hwnd);
    ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    MSG leftover;
    while (::PeekMessageW(&leftover, hwnd, kEventFlushMessage,
                          kNotificationFlushMessage, PM_REMOVE)) {
    }
    ::DestroyWindow(hwnd);
  }
}

void XueHuaNaviteBackgroundDownloaderPlugin::CleanupTrayIcon(HWND hwnd) {
  if (hwnd == nullptr) return;
  ::KillTimer(hwnd, kTrayCleanupTimerId);
  if (tray_icon_added_) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = 98401;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    tray_icon_added_ = false;
  }
}

void XueHuaNaviteBackgroundDownloaderPlugin::FlushTaskUpdates() {
  std::vector<flutter::EncodableValue> batch;
  {
    std::lock_guard<std::mutex> lock(event_queue_mutex_);
    batch.swap(pending_events_);
    event_dispatch_posted_ = false;
  }
  std::lock_guard<std::mutex> sink_lock(sink_mutex_);
  if (!event_sink_) {
    return;
  }
  for (const auto& event : batch) {
    event_sink_->Success(event);
  }
}

void XueHuaNaviteBackgroundDownloaderPlugin::FlushNotifications() {
  std::vector<PendingNotification> batch;
  HWND hwnd = nullptr;
  {
    std::lock_guard<std::mutex> lock(event_queue_mutex_);
    batch.swap(pending_notifications_);
    notification_dispatch_posted_ = false;
    if (dispatcher_alive_) {
      hwnd = event_hwnd_;
    }
  }
  if (hwnd == nullptr || shutting_down_.load()) {
    return;
  }
  for (const auto& item : batch) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = 98401;
    nid.uFlags = NIF_INFO | NIF_ICON | NIF_TIP;
    nid.hIcon = LoadIcon(nullptr, IDI_INFORMATION);
    nid.dwInfoFlags = item.info_flags;
    wcsncpy_s(nid.szInfoTitle, item.title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, item.body.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szTip, L"XueHua Background Downloader", _TRUNCATE);
    if (!tray_icon_added_) {
      if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        tray_icon_added_ = true;
      }
    } else {
      Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
  }
  if (tray_icon_added_) {
    ::SetTimer(hwnd, kTrayCleanupTimerId, kTrayCleanupDelayMs, nullptr);
  }
}

LRESULT CALLBACK
XueHuaNaviteBackgroundDownloaderPlugin::EventDispatcherWndProc(
    HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    ::SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    return ::DefWindowProcW(hwnd, message, wparam, lparam);
  }
  auto* self = reinterpret_cast<XueHuaNaviteBackgroundDownloaderPlugin*>(
      ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == kEventFlushMessage && self != nullptr) {
    self->FlushTaskUpdates();
    return 0;
  }
  if (message == kNotificationFlushMessage && self != nullptr) {
    self->FlushNotifications();
    return 0;
  }
  if (message == WM_TIMER && wparam == kTrayCleanupTimerId && self != nullptr) {
    self->CleanupTrayIcon(hwnd);
    return 0;
  }
  return ::DefWindowProcW(hwnd, message, wparam, lparam);
}

void XueHuaNaviteBackgroundDownloaderPlugin::EmitTaskUpdate(
    const TaskRecord& record) {
  flutter::EncodableValue event(record.ToMap());
  HWND target = nullptr;
  bool schedule = false;
  bool flush_now = false;
  bool queued = false;
  {
    std::lock_guard<std::mutex> lock(event_queue_mutex_);
    if (dispatcher_alive_ && event_hwnd_ != nullptr) {
      const bool on_platform_thread =
          ::GetWindowThreadProcessId(event_hwnd_, nullptr) ==
          ::GetCurrentThreadId();
      pending_events_.push_back(std::move(event));
      queued = true;
      if (on_platform_thread) {
        flush_now = true;
      } else if (!event_dispatch_posted_) {
        event_dispatch_posted_ = true;
        schedule = true;
        target = event_hwnd_;
      }
    }
  }

  if (!queued) return;
  if (flush_now) {
    FlushTaskUpdates();
    return;
  }
  if (schedule && target != nullptr &&
      !::PostMessageW(target, kEventFlushMessage, 0, 0)) {
    std::lock_guard<std::mutex> lock(event_queue_mutex_);
    event_dispatch_posted_ = false;
  }
}

void XueHuaNaviteBackgroundDownloaderPlugin::ShowSystemNotification(
    const TaskRecord& record, bool notifications_enabled) {
  if (!notifications_enabled || !record.notification_config.enabled) return;
  if (shutting_down_.load()) return;

  PendingNotification item;
  item.title = Utf8ToWide(
      record.notification_config.title.empty() ? record.file_name
                                               : record.notification_config.title);
  item.body = Utf8ToWide(
      record.status == "completed"
          ? ("Download complete: " + record.file_name)
          : ("Download failed: " + record.file_name));
  item.info_flags = (record.status == "failed") ? NIIF_ERROR : NIIF_INFO;

  HWND target = nullptr;
  bool schedule = false;
  bool flush_now = false;
  {
    std::lock_guard<std::mutex> lock(event_queue_mutex_);
    if (!dispatcher_alive_ || event_hwnd_ == nullptr) return;
    const bool on_platform_thread =
        ::GetWindowThreadProcessId(event_hwnd_, nullptr) ==
        ::GetCurrentThreadId();
    pending_notifications_.push_back(std::move(item));
    if (on_platform_thread) {
      flush_now = true;
    } else if (!notification_dispatch_posted_) {
      notification_dispatch_posted_ = true;
      schedule = true;
      target = event_hwnd_;
    }
  }

  if (flush_now) {
    FlushNotifications();
    return;
  }
  if (schedule && target != nullptr &&
      !::PostMessageW(target, kNotificationFlushMessage, 0, 0)) {
    std::lock_guard<std::mutex> lock(event_queue_mutex_);
    notification_dispatch_posted_ = false;
  }
}

void XueHuaNaviteBackgroundDownloaderPlugin::PersistTasksLocked() {
  std::string path = GetPersistenceFilePath();
  fs::path dest_path = fs::u8path(path);
  fs::path tmp_path = fs::u8path(path + ".tmp");
  std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
  if (!ofs.is_open()) return;
  for (const auto& kv : tasks_) {
    const TaskRecord& r = kv.second;
    ofs << r.task_id << "\t" << r.url << "\t" << r.save_directory << "\t"
        << r.file_name << "\t" << r.save_path << "\t" << r.status << "\t"
        << r.group << "\t" << r.priority << "\t" << r.downloaded_bytes << "\t"
        << r.total_bytes << "\t" << r.created_at_ms << "\t" << r.updated_at_ms
        << "\n";
  }
  ofs.flush();
  const bool write_ok = ofs.good();
  ofs.close();
  if (!write_ok) {
    std::error_code ec;
    fs::remove(tmp_path, ec);
    return;
  }
  if (!::MoveFileExW(tmp_path.c_str(), dest_path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    std::error_code ec;
    fs::remove(dest_path, ec);
    fs::rename(tmp_path, dest_path, ec);
  }
}

void XueHuaNaviteBackgroundDownloaderPlugin::LoadPersistedTasksLocked() {
  std::string path = GetPersistenceFilePath();
  std::ifstream ifs(fs::u8path(path));
  if (!ifs.is_open()) return;
  std::string line;
  while (std::getline(ifs, line)) {
    if (line.empty()) continue;
    std::stringstream ss(line);
    std::vector<std::string> cols;
    std::string col;
    while (std::getline(ss, col, '\t')) {
      cols.push_back(col);
    }
    if (cols.size() < 12) continue;
    TaskRecord r;
    r.task_id = cols[0];
    r.url = cols[1];
    r.save_directory = cols[2];
    r.file_name = cols[3];
    r.save_path = cols[4];
    r.status = cols[5];
    if (r.status == "running" || r.status == "queued") {
      if (auto_resume_on_startup_) {
        r.status = "queued";
      } else {
        r.status = "paused";
        startup_interrupted_task_ids_.insert(r.task_id);
      }
    }
    r.group = cols[6];
    r.priority = cols[7];
    if (!DownloadFileHelper::TryParseInt64(cols[8], &r.downloaded_bytes) ||
        !DownloadFileHelper::TryParseInt64(cols[9], &r.total_bytes) ||
        !DownloadFileHelper::TryParseInt64(cols[10], &r.created_at_ms) ||
        !DownloadFileHelper::TryParseInt64(cols[11], &r.updated_at_ms)) {
      continue;
    }
    r.progress = (r.total_bytes > 0)
                     ? std::clamp(static_cast<double>(r.downloaded_bytes) /
                                      static_cast<double>(r.total_bytes),
                                  0.0, 1.0)
                     : 0.0;
    if (r.status != "completed") {
      SyncDownloadedBytesFromDiskLocked(&r);
    }
    tasks_[r.task_id] = r;
  }
}

std::set<std::string>
XueHuaNaviteBackgroundDownloaderPlugin::ReservedTaskPathsLocked(
    const std::string& exclude_task_id) const {
  std::set<std::string> reserved;
  for (const auto& kv : tasks_) {
    if (kv.first == exclude_task_id) continue;
    const std::string& st = kv.second.status;
    if (st == "completed" || st == "canceled" || st == "failed") continue;
    reserved.insert(
        DownloadFileHelper::NormalizePathKey(fs::u8path(kv.second.save_path)));
  }
  return reserved;
}

std::string XueHuaNaviteBackgroundDownloaderPlugin::GetPersistenceFilePath()
    const {
  fs::path dir = fs::u8path(GetDefaultDownloadDirectory());
  return (dir / "xue_hua_downloader_tasks.tsv").u8string();
}

std::string
XueHuaNaviteBackgroundDownloaderPlugin::GetDefaultDownloadDirectory() const {
  PWSTR raw_path = nullptr;
  std::string result;
  if (SUCCEEDED(
          SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &raw_path)) &&
      raw_path) {
    result = WideToUtf8(raw_path);
    CoTaskMemFree(raw_path);
  } else {
    result = fs::temp_directory_path().u8string();
  }
  fs::path dir = fs::u8path(result) / "XueHuaDownloads";
  std::error_code ec;
  fs::create_directories(dir, ec);
  return dir.u8string();
}

}  // namespace xue_hua_navite_background_downloader
