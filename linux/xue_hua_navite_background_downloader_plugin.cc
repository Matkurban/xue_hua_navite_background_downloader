#include "include/xue_hua_navite_background_downloader/xue_hua_navite_background_downloader_plugin.h"

#include <fcntl.h>
#include <flutter_linux/flutter_linux.h>
#include <gio/gio.h>
#include <glib.h>
#include <gtk/gtk.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(HAVE_LIBCURL)
#include <curl/curl.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "xue_hua_navite_background_downloader_plugin_private.h"

namespace fs = std::filesystem;

namespace {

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
 * @brief 将优先级字符串映射为数值等级 / Maps priority wire string to numeric rank.
 */
int PriorityLevel(const std::string& p) {
  if (p == "critical") return 3;
  if (p == "high") return 2;
  if (p == "normal") return 1;
  return 0;
}

/**
 * @brief 清理文件名中的非法字符 / Sanitizes illegal filename characters.
 */
std::string SanitizeFileName(const std::string& name) {
  std::string out = name;
  for (char& c : out) {
    if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
        c == '"' || c == '<' || c == '>' || c == '|') {
      c = '_';
    }
  }
  if (out.empty()) {
    return "download_" + std::to_string(NowMs()) + ".bin";
  }
  return out;
}

/**
 * @brief 从 URL 路径推断文件名 / Infers filename from URL path.
 */
std::string InferFileNameFromUrl(const std::string& url) {
  auto qpos = url.find('?');
  std::string clean = (qpos == std::string::npos) ? url : url.substr(0, qpos);
  auto slash = clean.find_last_of('/');
  if (slash != std::string::npos && slash + 1 < clean.size()) {
    return SanitizeFileName(clean.substr(slash + 1));
  }
  return "download_" + std::to_string(NowMs()) + ".bin";
}

/**
 * @brief 按冲突策略解析目标路径（uniqueName 避开 .part 与 .part.meta） / Resolves destination path avoiding .part and .part.meta.
 */
fs::path ResolveDestinationPath(const fs::path& dir,
                                const std::string& file_name,
                                const std::string& conflict_resolution) {
  fs::path initial = dir / file_name;
  if (conflict_resolution != "uniqueName" || !fs::exists(initial)) {
    return initial;
  }
  fs::path stem = initial.stem();
  fs::path ext = initial.extension();
  int counter = 1;
  while (true) {
    std::string candidate_name =
        stem.string() + " (" + std::to_string(counter) + ")" + ext.string();
    fs::path candidate = dir / candidate_name;
    fs::path part = fs::path(candidate.string() + ".part");
    fs::path meta = fs::path(candidate.string() + ".part.meta");
    if (!fs::exists(candidate) && !fs::exists(part) && !fs::exists(meta)) {
      return candidate;
    }
    counter++;
  }
}

/**
 * @brief 使用 GLib 流式计算文件 MD5 或 SHA-256 哈希 / Computes streaming MD5 or SHA-256 checksum using GLib.
 */
std::string ComputeFileChecksumGlib(const fs::path& path,
                                    const std::string& algorithm) {
  GChecksumType type = (algorithm == "md5" || algorithm == "MD5")
                           ? G_CHECKSUM_MD5
                           : G_CHECKSUM_SHA256;
  GChecksum* checksum = g_checksum_new(type);
  if (!checksum) return "";

  std::ifstream ifs(path, std::ios::binary);
  if (!ifs.is_open()) {
    g_checksum_free(checksum);
    return "";
  }
  std::vector<char> buf(32 * 1024);
  while (ifs.good()) {
    ifs.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    std::streamsize n = ifs.gcount();
    if (n > 0) {
      g_checksum_update(checksum,
                        reinterpret_cast<const guchar*>(buf.data()), n);
    }
  }
  std::string result(g_checksum_get_string(checksum));
  g_checksum_free(checksum);
  return result;
}

/**
 * @brief 获取 Linux 默认下载目录 / Returns default Linux download directory.
 */
std::string DefaultDownloadDir() {
  const char* dl = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
  fs::path base = dl ? fs::path(dl) : fs::temp_directory_path();
  fs::path dir = base / "XueHuaDownloads";
  std::error_code ec;
  fs::create_directories(dir, ec);
  return dir.string();
}

/**
 * @brief 返回主任务存储 TSV 文件路径 / Returns path to `xue_hua_downloader_tasks.tsv`.
 */
std::string TaskStorePath() {
  return (fs::path(DefaultDownloadDir()) / "xue_hua_downloader_tasks.tsv")
      .string();
}

/**
 * @brief 检查目标目录可用磁盘空间是否满足需求 / Checks available disk space via std::filesystem::space.
 */
bool HasEnoughDiskSpace(const std::string& dir_path, int64_t required_bytes) {
  if (required_bytes <= 0) return true;
  std::error_code ec;
  auto sp = fs::space(fs::path(dir_path), ec);
  if (ec) return true;
  return static_cast<int64_t>(sp.available) >= required_bytes;
}

/**
 * @brief 从 FlValue 映射读取字符串字段 / Reads string value from FlValue map.
 */
std::string GetFlString(FlValue* map, const char* key,
                        const std::string& fallback = "") {
  if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return fallback;
  FlValue* v = fl_value_lookup_string(map, key);
  if (v && fl_value_get_type(v) == FL_VALUE_TYPE_STRING) {
    return fl_value_get_string(v);
  }
  return fallback;
}

/**
 * @brief 从 FlValue 映射读取布尔字段 / Reads bool value from FlValue map.
 */
bool GetFlBool(FlValue* map, const char* key, bool fallback = false) {
  if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return fallback;
  FlValue* v = fl_value_lookup_string(map, key);
  if (v && fl_value_get_type(v) == FL_VALUE_TYPE_BOOL) {
    return fl_value_get_bool(v);
  }
  return fallback;
}

/**
 * @brief 从 FlValue 映射读取 64 位整型字段 / Reads int64 value from FlValue map.
 */
int64_t GetFlInt(FlValue* map, const char* key, int64_t fallback = 0) {
  if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return fallback;
  FlValue* v = fl_value_lookup_string(map, key);
  if (v && fl_value_get_type(v) == FL_VALUE_TYPE_INT) {
    return fl_value_get_int(v);
  }
  return fallback;
}

/**
 * @brief 检查 FlValue 映射是否包含非空整型字段 / Checks if FlValue map contains an integer key.
 */
bool HasFlInt(FlValue* map, const char* key) {
  if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return false;
  FlValue* v = fl_value_lookup_string(map, key);
  return v && fl_value_get_type(v) == FL_VALUE_TYPE_INT;
}

/**
 * @brief 将 ASCII 字符串转为小写 / Converts ASCII string to lowercase.
 */
std::string AsciiLower(std::string value) {
  for (char& ch : value) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return value;
}

/**
 * @brief 去除字符串首尾空白 / Trims leading and trailing ASCII whitespace.
 */
std::string Trim(std::string s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
    s.erase(s.begin());
  }
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
    s.pop_back();
  }
  return s;
}

/**
 * @brief 从 FlValue 读取字符串键值对映射 / Reads string-to-string map from FlValue.
 */
void ReadFlStringMap(FlValue* map, const char* key,
                     std::map<std::string, std::string>* out) {
  if (!map || !out || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return;
  FlValue* child = fl_value_lookup_string(map, key);
  if (!child || fl_value_get_type(child) != FL_VALUE_TYPE_MAP) return;
  const size_t count = fl_value_get_length(child);
  for (size_t i = 0; i < count; ++i) {
    FlValue* map_key = fl_value_get_map_key(child, i);
    FlValue* map_value = fl_value_get_map_value(child, i);
    if (!map_key || !map_value) continue;
    if (fl_value_get_type(map_key) != FL_VALUE_TYPE_STRING) continue;
    if (fl_value_get_type(map_value) != FL_VALUE_TYPE_STRING) continue;
    (*out)[fl_value_get_string(map_key)] = fl_value_get_string(map_value);
  }
}

/**
 * @brief 分片多线程下载配置记录 / Native multipart download configuration record.
 */
struct MultipartConfigRecord {
  bool enabled = true;
  int threads_per_task = 3;
  int64_t min_file_size_bytes = 2LL * 1024LL * 1024LL;
  int64_t min_chunk_size_bytes = 512LL * 1024LL;
  int64_t max_chunk_size_bytes = 0;
  std::string probe_strategy = "rangeGet";
  int chunk_max_retries = 3;
  int64_t retry_base_delay_ms = 500;
  int64_t retry_max_delay_ms = 5000;
  bool fallback_to_single_stream = true;
  bool validate_range_consistency = true;
  bool preallocate_file = true;

  /** @brief 从 FlValue 映射解析并钳位分片配置 / Parses and clamps config from FlValue map. */
  static MultipartConfigRecord FromFlValue(FlValue* map) {
    MultipartConfigRecord cfg;
    if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return cfg;
    cfg.enabled = GetFlBool(map, "enabled", true);
    cfg.threads_per_task = std::clamp<int>(
        static_cast<int>(GetFlInt(map, "threadsPerTask", 3)), 1, 16);
    cfg.min_file_size_bytes = std::max<int64_t>(
        0, GetFlInt(map, "minFileSizeBytes", 2LL * 1024LL * 1024LL));
    cfg.min_chunk_size_bytes =
        std::max<int64_t>(1, GetFlInt(map, "minChunkSizeBytes", 512LL * 1024LL));
    cfg.max_chunk_size_bytes =
        std::max<int64_t>(0, GetFlInt(map, "maxChunkSizeBytes", 0));
    cfg.probe_strategy = GetFlString(map, "probeStrategy", "rangeGet");
    cfg.chunk_max_retries =
        std::max<int>(0, static_cast<int>(GetFlInt(map, "chunkMaxRetries", 3)));
    cfg.retry_base_delay_ms =
        std::max<int64_t>(100, GetFlInt(map, "retryBaseDelayMs", 500));
    cfg.retry_max_delay_ms = std::max<int64_t>(
        cfg.retry_base_delay_ms, GetFlInt(map, "retryMaxDelayMs", 5000));
    cfg.fallback_to_single_stream =
        GetFlBool(map, "fallbackToSingleStream", true);
    cfg.validate_range_consistency =
        GetFlBool(map, "validateRangeConsistency", true);
    cfg.preallocate_file = GetFlBool(map, "preallocateFile", true);
    return cfg;
  }
};

/**
 * @brief 单个下载分片状态记录 / State record for an individual download chunk.
 */
struct ChunkRecord {
  int index = 0;
  int64_t start_byte = 0;
  int64_t end_byte = -1;
  int64_t downloaded_bytes = 0;
  std::string status = "pending";
  int retry_count = 0;

  /** @brief 返回分片总字节长度 / Returns total byte length of this chunk. */
  int64_t TotalBytes() const {
    return end_byte >= start_byte ? (end_byte - start_byte + 1) : 0;
  }

  /** @brief 返回分片是否已完成 / Returns whether this chunk is completed. */
  bool IsCompleted() const {
    const int64_t tot = TotalBytes();
    return status == "completed" || (tot > 0 && downloaded_bytes >= tot);
  }

  /** @brief 序列化为 FlValue 映射 / Serializes chunk into FlValue map. */
  FlValue* ToFlValue() const {
    FlValue* m = fl_value_new_map();
    fl_value_set_string_take(m, "index", fl_value_new_int(index));
    fl_value_set_string_take(m, "startByte", fl_value_new_int(start_byte));
    fl_value_set_string_take(m, "endByte", fl_value_new_int(end_byte));
    fl_value_set_string_take(m, "downloadedBytes",
                             fl_value_new_int(downloaded_bytes));
    fl_value_set_string_take(m, "status", fl_value_new_string(status.c_str()));
    fl_value_set_string_take(m, "retryCount", fl_value_new_int(retry_count));
    return m;
  }
};

/**
 * @brief `.part.meta` Sidecar 分片元数据持久化结构 / Sidecar metadata persisted in `.part.meta`.
 */
struct SidecarMetadata {
  int version = 1;
  std::string url;
  int64_t total_bytes = -1;
  std::string etag;
  std::string last_modified;
  std::vector<ChunkRecord> chunks;

  /** @brief 校验 URL 与分片连续覆盖 `[0, total_bytes - 1]` / Validates URL and contiguous ranges. */
  bool IsValidFor(const std::string& expected_url) const {
    if (url != expected_url || total_bytes <= 0 || chunks.empty()) return false;
    int64_t expected_start = 0;
    for (const auto& c : chunks) {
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
};

/**
 * @brief 规划分片字节区间列表 / Plans contiguous byte ranges for a multipart download task.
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
    int64_t eff_min = std::max<int64_t>(1, config.min_chunk_size_bytes);
    int64_t chunk_sz = std::max(eff_min, config.max_chunk_size_bytes);
    int64_t cnt = (total_bytes + chunk_sz - 1) / chunk_sz;
    chunk_count = static_cast<int>(std::clamp<int64_t>(cnt, 1, 1024));
  } else {
    int64_t eff_min =
        (config.min_file_size_bytes > 0 &&
         config.min_file_size_bytes < config.min_chunk_size_bytes)
            ? std::max<int64_t>(1, config.min_file_size_bytes /
                                       std::max(1, config.threads_per_task))
            : std::max<int64_t>(1, config.min_chunk_size_bytes);
    int64_t max_by_size = std::max<int64_t>(1, total_bytes / eff_min);
    int64_t chosen =
        std::min<int64_t>(static_cast<int64_t>(config.threads_per_task),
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
  try {
    int64_t start = std::stoll(lower.substr(pos, dash - pos));
    int64_t end = std::stoll(lower.substr(dash + 1, slash - dash - 1));
    std::string tail = Trim(lower.substr(slash + 1));
    int64_t total = (tail == "*" || tail.empty()) ? -1 : std::stoll(tail);
    if (out_start) *out_start = start;
    if (out_end) *out_end = end;
    if (out_total) *out_total = total;
    return start >= 0 && end >= start;
  } catch (...) {
    return false;
  }
}

/**
 * @brief 从 Content-Range 响应头解析文件总字节数 / Parses total bytes from Content-Range header.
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
  std::string tail = Trim(header.substr(slash + 1));
  if (tail == "*" || tail.empty()) return -1;
  try {
    return std::stoll(tail);
  } catch (...) {
    return -1;
  }
}

/**
 * @brief 原子写入 .part.meta Sidecar 元数据文件 / Atomically writes `.part.meta` sidecar metadata.
 */
void WriteSidecarMetadata(const std::string& save_path,
                          const SidecarMetadata& meta) {
  fs::path dest(save_path + ".part.meta");
  fs::path tmp(save_path + ".part.meta.tmp");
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
  std::error_code ec;
  if (!ok) {
    fs::remove(tmp, ec);
    return;
  }
  fs::rename(tmp, dest, ec);
  if (ec) fs::remove(tmp, ec);
}

/**
 * @brief 读取并解析 .part.meta Sidecar 元数据文件 / Reads and parses `.part.meta` sidecar metadata.
 */
bool ReadSidecarMetadata(const std::string& save_path, SidecarMetadata* out) {
  if (!out) return false;
  std::ifstream ifs(save_path + ".part.meta");
  if (!ifs.is_open()) return false;
  std::string line;
  if (!std::getline(ifs, line) || line.rfind("V1\t", 0) != 0) return false;
  std::vector<std::string> hdr;
  std::stringstream ss(line);
  std::string col;
  while (std::getline(ss, col, '\t')) hdr.push_back(col);
  if (hdr.size() < 6) return false;
  try {
    SidecarMetadata meta;
    meta.version = 1;
    meta.url = hdr[1];
    meta.total_bytes = std::stoll(hdr[2]);
    meta.etag = hdr[3];
    meta.last_modified = hdr[4];
    while (std::getline(ifs, line)) {
      if (line.rfind("C\t", 0) != 0) continue;
      std::vector<std::string> cols;
      std::stringstream css(line);
      while (std::getline(css, col, '\t')) cols.push_back(col);
      if (cols.size() < 7) continue;
      ChunkRecord c;
      c.index = std::stoi(cols[1]);
      c.start_byte = std::stoll(cols[2]);
      c.end_byte = std::stoll(cols[3]);
      c.downloaded_bytes = std::stoll(cols[4]);
      c.status = cols[5];
      c.retry_count = std::stoi(cols[6]);
      meta.chunks.push_back(c);
    }
    *out = std::move(meta);
    return true;
  } catch (...) {
    return false;
  }
}

/**
 * @brief 删除 .part.meta 与 .part.meta.tmp 文件 / Deletes `.part.meta` and `.part.meta.tmp`.
 */
void DeleteSidecarFiles(const std::string& save_path) {
  std::error_code ec;
  fs::remove(save_path + ".part.meta", ec);
  fs::remove(save_path + ".part.meta.tmp", ec);
}

/**
 * @brief 使用 POSIX pwrite 循环写入完整字节（处理 EINTR 与部分写） / Writes all bytes at offset via POSIX pwrite handling EINTR and partial writes.
 */
bool PwriteAll(int fd, const char* data, size_t len, int64_t offset) {
  size_t done = 0;
  while (done < len) {
    ssize_t n =
        ::pwrite(fd, data + done, len - done, static_cast<off_t>(offset + done));
    if (n < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    done += static_cast<size_t>(n);
  }
  return true;
}

/**
 * @brief 响应停止标志的可中断短时间片休眠 / Sleeps interruptibly in <=50ms slices.
 * @param delay_ms 目标休眠时长（毫秒） / Target sleep duration in milliseconds.
 * @param stop1 主停止标志（如任务取消或暂停） / Primary stop flag (task cancel or pause).
 * @param stop2 次停止标志（如引擎关闭标志） / Secondary stop flag (engine shutdown).
 * @param stop3 可选第三停止标志（如远端文件变更中止标志） / Optional third stop flag (e.g., remote change abort).
 */
void SleepInterruptibly(int64_t delay_ms,
                        const std::atomic<bool>& stop1,
                        const std::atomic<bool>& stop2,
                        const std::atomic<bool>* stop3 = nullptr) {
  int64_t remaining = delay_ms;
  while (remaining > 0 && !stop1.load() && !stop2.load() &&
         (!stop3 || !stop3->load())) {
    int64_t slice = std::min<int64_t>(50, remaining);
    std::this_thread::sleep_for(std::chrono::milliseconds(slice));
    remaining -= slice;
  }
}

/**
 * @brief 可中断的全局 HTTP 连接许可池 / Interruptible global HTTP connection permit pool.
 */
class ConnectionPermitPool {
 public:
  explicit ConnectionPermitPool(int initial_max)
      : max_permits_(std::clamp(initial_max, 1, 64)) {}

  /** @brief 更新全局连接上限 / Updates maximum concurrent permits. */
  void UpdateMaxPermits(int new_max) {
    {
      std::lock_guard<std::mutex> lock(mu_);
      max_permits_ = std::clamp(new_max, 1, 64);
    }
    cv_.notify_all();
  }

  /** @brief 申请连接许可，每 50ms 响应停止标志 / Acquires a permit polling stop flags every 50ms. */
  bool Acquire(const std::atomic<bool>& stop_flag,
               const std::atomic<bool>& shutting_down,
               const std::atomic<bool>* abort_flag = nullptr) {
    std::unique_lock<std::mutex> lock(mu_);
    while (in_use_ >= max_permits_) {
      if (stop_flag.load() || shutting_down.load() ||
          (abort_flag && abort_flag->load())) {
        return false;
      }
      cv_.wait_for(lock, std::chrono::milliseconds(50));
    }
    if (stop_flag.load() || shutting_down.load() ||
        (abort_flag && abort_flag->load())) {
      return false;
    }
    ++in_use_;
    return true;
  }

  /** @brief 归还连接许可 / Releases one permit. */
  void Release() {
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (in_use_ > 0) --in_use_;
    }
    cv_.notify_all();
  }

 private:
  std::mutex mu_;
  std::condition_variable cv_;
  int max_permits_ = 12;
  int in_use_ = 0;
};

/**
 * @brief 线程安全的令牌桶带宽限速器 / Thread-safe token-bucket bandwidth limiter.
 */
class BandwidthLimiter {
 public:
  explicit BandwidthLimiter(int64_t bytes_per_sec)
      : bytes_per_sec_(std::max<int64_t>(0, bytes_per_sec)),
        available_tokens_(
            static_cast<double>(std::max<int64_t>(0, bytes_per_sec))),
        last_refill_ms_(NowMs()) {}

  /** @brief 更新限速速率（字节/秒，0 表示不限速） / Updates rate limit in bytes/sec. */
  void UpdateRate(int64_t new_rate) {
    std::lock_guard<std::mutex> lock(mu_);
    const int64_t clamped = std::max<int64_t>(0, new_rate);
    bytes_per_sec_.store(clamped);
    available_tokens_ = static_cast<double>(clamped);
    last_refill_ms_ = NowMs();
  }

  /** @brief 消费令牌并在超限时短时间片休眠 / Consumes tokens and sleeps interruptibly when throttled. */
  void Consume(int64_t bytes,
               const std::atomic<bool>& stop_flag,
               const std::atomic<bool>& shutting_down,
               const std::atomic<bool>* abort_flag = nullptr) {
    const int64_t rate = bytes_per_sec_.load();
    if (rate <= 0 || bytes <= 0) return;
    int64_t sleep_ms = 0;
    {
      std::lock_guard<std::mutex> lock(mu_);
      const int64_t now = NowMs();
      const double elapsed_sec =
          static_cast<double>(std::max<int64_t>(0, now - last_refill_ms_)) /
          1000.0;
      last_refill_ms_ = now;
      available_tokens_ = std::min(static_cast<double>(rate),
                                   available_tokens_ + elapsed_sec * rate);
      available_tokens_ -= static_cast<double>(bytes);
      if (available_tokens_ < 0.0) {
        sleep_ms = std::max<int64_t>(
            1, static_cast<int64_t>((-available_tokens_ / rate) * 1000.0));
      }
    }
    if (sleep_ms > 0) {
      SleepInterruptibly(sleep_ms, stop_flag, shutting_down, abort_flag);
    }
  }

 private:
  std::mutex mu_;
  std::atomic<int64_t> bytes_per_sec_{0};
  double available_tokens_ = 0.0;
  int64_t last_refill_ms_ = 0;
};

/**
 * @brief Linux 平台完整下载任务记录 / Full Linux download task record.
 */
struct LinuxTaskRecord {
  std::string task_id;
  std::string url;
  std::string save_directory;
  std::string file_name;
  std::string save_path;
  std::string status = "queued";
  std::string group = "default";
  std::string priority = "normal";
  std::string conflict_resolution = "overwrite";
  std::string method = "GET";
  std::string post_body;
  int64_t downloaded_bytes = 0;
  int64_t total_bytes = -1;
  double progress = 0.0;
  double bytes_per_second = 0.0;
  int64_t estimated_remaining_ms = -1;
  int retry_count = 0;
  int max_retries = 2;
  bool supports_resume = true;
  bool allow_pause = true;
  bool requires_unmetered_network = false;
  std::string expected_checksum;
  std::string checksum_algorithm = "sha256";
  std::string computed_checksum;
  std::string etag;
  std::string last_modified;
  std::string error_code;
  std::string error_message;
  int http_status_code = 0;
  bool error_recoverable = true;
  int64_t created_at_ms = 0;
  int64_t updated_at_ms = 0;
  int64_t completed_at_ms = 0;
  std::map<std::string, std::string> headers;
  std::map<std::string, std::string> metadata;
  bool notify_enabled = true;
  std::string notify_title;
  bool has_multipart_override = false;
  MultipartConfigRecord multipart_config;
  bool has_max_bytes_per_second = false;
  int64_t max_bytes_per_second = 0;
  bool has_retry_base_delay_ms = false;
  int64_t retry_base_delay_ms = 500;
  bool has_expected_file_size = false;
  int64_t expected_file_size = -1;
  bool is_multipart = false;
  int chunk_count = 1;
  int active_chunk_count = 0;
  std::vector<ChunkRecord> chunks;

  /** @brief 序列化为平台通道 FlValue 映射 / Serializes task snapshot to FlValue map. */
  FlValue* ToFlValue() const {
    FlValue* m = fl_value_new_map();
    fl_value_set_string_take(m, "taskId", fl_value_new_string(task_id.c_str()));
    fl_value_set_string_take(m, "url", fl_value_new_string(url.c_str()));
    fl_value_set_string_take(m, "saveDirectory",
                             fl_value_new_string(save_directory.c_str()));
    fl_value_set_string_take(m, "fileName",
                             fl_value_new_string(file_name.c_str()));
    fl_value_set_string_take(m, "savePath",
                             fl_value_new_string(save_path.c_str()));
    fl_value_set_string_take(m, "status", fl_value_new_string(status.c_str()));
    fl_value_set_string_take(m, "group", fl_value_new_string(group.c_str()));
    fl_value_set_string_take(m, "priority",
                             fl_value_new_string(priority.c_str()));
    fl_value_set_string_take(m, "conflictResolution",
                             fl_value_new_string(conflict_resolution.c_str()));
    fl_value_set_string_take(m, "downloadedBytes",
                             fl_value_new_int(downloaded_bytes));
    fl_value_set_string_take(m, "totalBytes", fl_value_new_int(total_bytes));
    fl_value_set_string_take(m, "progress", fl_value_new_float(progress));
    fl_value_set_string_take(m, "bytesPerSecond",
                             fl_value_new_float(bytes_per_second));
    fl_value_set_string_take(m, "estimatedRemainingMs",
                             fl_value_new_int(estimated_remaining_ms));
    fl_value_set_string_take(m, "retryCount", fl_value_new_int(retry_count));
    fl_value_set_string_take(m, "maxRetries", fl_value_new_int(max_retries));
    fl_value_set_string_take(m, "supportsResume",
                             fl_value_new_bool(supports_resume));
    fl_value_set_string_take(m, "requiresUnmeteredNetwork",
                             fl_value_new_bool(requires_unmetered_network));
    fl_value_set_string_take(
        m, "expectedChecksum",
        expected_checksum.empty()
            ? fl_value_new_null()
            : fl_value_new_string(expected_checksum.c_str()));
    fl_value_set_string_take(m, "checksumAlgorithm",
                             fl_value_new_string(checksum_algorithm.c_str()));
    fl_value_set_string_take(
        m, "computedChecksum",
        computed_checksum.empty()
            ? fl_value_new_null()
            : fl_value_new_string(computed_checksum.c_str()));
    fl_value_set_string_take(
        m, "eTag",
        etag.empty() ? fl_value_new_null()
                     : fl_value_new_string(etag.c_str()));

    if (!error_code.empty()) {
      FlValue* err = fl_value_new_map();
      fl_value_set_string_take(err, "code",
                               fl_value_new_string(error_code.c_str()));
      fl_value_set_string_take(err, "message",
                               fl_value_new_string(error_message.c_str()));
      if (http_status_code > 0) {
        fl_value_set_string_take(err, "httpStatusCode",
                                 fl_value_new_int(http_status_code));
      } else {
        fl_value_set_string_take(err, "httpStatusCode", fl_value_new_null());
      }
      fl_value_set_string_take(err, "isRecoverable",
                               fl_value_new_bool(error_recoverable));
      fl_value_set_string_take(m, "error", err);
    } else {
      fl_value_set_string_take(m, "error", fl_value_new_null());
    }

    fl_value_set_string_take(m, "createdAtMs",
                             fl_value_new_int(created_at_ms));
    fl_value_set_string_take(m, "updatedAtMs",
                             fl_value_new_int(updated_at_ms));
    fl_value_set_string_take(
        m, "completedAtMs",
        completed_at_ms > 0 ? fl_value_new_int(completed_at_ms)
                            : fl_value_new_null());

    FlValue* h_map = fl_value_new_map();
    for (const auto& kv : headers) {
      fl_value_set_string_take(h_map, kv.first.c_str(),
                               fl_value_new_string(kv.second.c_str()));
    }
    fl_value_set_string_take(m, "headers", h_map);

    FlValue* meta_map = fl_value_new_map();
    for (const auto& kv : metadata) {
      fl_value_set_string_take(meta_map, kv.first.c_str(),
                               fl_value_new_string(kv.second.c_str()));
    }
    fl_value_set_string_take(m, "metadata", meta_map);

    FlValue* n_map = fl_value_new_map();
    fl_value_set_string_take(n_map, "enabled",
                             fl_value_new_bool(notify_enabled));
    fl_value_set_string_take(
        n_map, "title",
        notify_title.empty() ? fl_value_new_null()
                             : fl_value_new_string(notify_title.c_str()));
    fl_value_set_string_take(n_map, "showProgress", fl_value_new_bool(true));
    fl_value_set_string_take(m, "notificationConfig", n_map);

    fl_value_set_string_take(m, "isMultipart", fl_value_new_bool(is_multipart));
    fl_value_set_string_take(m, "chunkCount", fl_value_new_int(chunk_count));
    fl_value_set_string_take(m, "activeChunkCount",
                             fl_value_new_int(active_chunk_count));
    FlValue* chunk_list = fl_value_new_list();
    for (const auto& c : chunks) {
      fl_value_append_take(chunk_list, c.ToFlValue());
    }
    fl_value_set_string_take(m, "chunks", chunk_list);
    return m;
  }
};

}  // namespace

#define XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN(obj) \
  (G_TYPE_CHECK_INSTANCE_CAST(                           \
      (obj), xue_hua_navite_background_downloader_plugin_get_type(), \
      XueHuaNaviteBackgroundDownloaderPlugin))

struct _XueHuaNaviteBackgroundDownloaderPlugin {
  GObject parent_instance;
  FlMethodChannel* method_channel;
  FlEventChannel* event_channel;
  bool event_listening;
};

G_DEFINE_TYPE(XueHuaNaviteBackgroundDownloaderPlugin,
              xue_hua_navite_background_downloader_plugin,
              g_object_get_type())

namespace {

/**
 * @brief Linux 平台多线程分片下载核心引擎（基于 libcurl + POSIX pwrite + GLib）。
 *
 * Core multi-task parallel multipart download engine for Linux using libcurl, POSIX pwrite, and GLib.
 */
class LinuxDownloaderEngine {
 public:
  /** @brief 获取引擎进程级单例 / Returns process-wide singleton engine instance. */
  static LinuxDownloaderEngine& Instance() {
    static LinuxDownloaderEngine inst;
    return inst;
  }

  /** @brief 析构引擎，停止所有工作线程并等待 join 完成 / Stops and joins all worker threads on destruction. */
  ~LinuxDownloaderEngine() {
    shutting_down_.store(true);
    std::vector<WorkerThreadEntry> threads_to_join;
    {
      std::lock_guard<std::mutex> lock(mu_);
      for (auto& kv : active_stops_) {
        kv.second->stopped.store(true);
      }
      threads_to_join.swap(worker_threads_);
    }
    for (auto& entry : threads_to_join) {
      if (entry.thread.joinable()) {
        entry.thread.join();
      }
    }
  }

  /** @brief 绑定 Flutter 插件实例并加载持久化任务 / Attaches Flutter plugin and loads persisted tasks. */
  void AttachPlugin(XueHuaNaviteBackgroundDownloaderPlugin* plugin) {
    std::lock_guard<std::mutex> lock(mu_);
    plugin_ = plugin;
    if (!loaded_) {
      loaded_ = true;
      LoadPersistedLocked();
    }
  }

  /** @brief 解绑 Flutter 插件实例 / Detaches Flutter plugin reference. */
  void DetachPlugin(XueHuaNaviteBackgroundDownloaderPlugin* plugin) {
    std::lock_guard<std::mutex> lock(mu_);
    if (plugin_ == plugin) {
      plugin_ = nullptr;
    }
  }

  /** @brief 分发处理来自 Flutter 侧的方法通道调用 / Dispatches incoming method channel calls. */
  FlMethodResponse* HandleCall(const char* method, FlValue* args) {
    std::lock_guard<std::mutex> lock(mu_);
    if (strcmp(method, "configure") == 0) {
      if (args && fl_value_get_type(args) == FL_VALUE_TYPE_MAP) {
        max_concurrent_tasks_ = std::clamp<int>(
            static_cast<int>(GetFlInt(args, "maxConcurrentTasks", 3)), 1, 16);
        connect_timeout_ms_ = std::max<int>(
            1000, static_cast<int>(GetFlInt(args, "connectTimeoutMs", 15000)));
        read_timeout_ms_ = std::max<int>(
            1000, static_cast<int>(GetFlInt(args, "readTimeoutMs", 30000)));
        progress_interval_ms_ = std::max<int64_t>(
            50, GetFlInt(args, "progressUpdateIntervalMs", 250));
        enable_notifications_ = GetFlBool(args, "enableNotifications", true);
        user_agent_ = GetFlString(args, "userAgent",
                                  "XueHuaNativeBackgroundDownloader/1.1.0");
        auto_resume_ = GetFlBool(args, "autoResumeOnStartup", false);
        default_headers_.clear();
        ReadFlStringMap(args, "defaultHeaders", &default_headers_);

        FlValue* mp_val = fl_value_lookup_string(args, "multipartConfig");
        if (mp_val && fl_value_get_type(mp_val) == FL_VALUE_TYPE_MAP) {
          multipart_config_ = MultipartConfigRecord::FromFlValue(mp_val);
        }
        max_total_connections_ = std::clamp<int>(
            static_cast<int>(GetFlInt(args, "maxTotalConnections", 12)), 1, 64);
        connection_pool_.UpdateMaxPermits(max_total_connections_);
        max_bytes_per_second_ =
            std::max<int64_t>(0, GetFlInt(args, "maxBytesPerSecond", 0));
        global_bandwidth_limiter_.UpdateRate(max_bytes_per_second_);
        buffer_size_bytes_ = std::clamp<int>(
            static_cast<int>(GetFlInt(args, "bufferSizeBytes", 64 * 1024)),
            8192, 1048576);
        check_disk_space_ = GetFlBool(args, "checkDiskSpace", true);
        max_redirects_ = std::clamp<int>(
            static_cast<int>(GetFlInt(args, "maxRedirects", 10)), 0, 30);
      }
      ScheduleQueueLocked();
      g_autoptr(FlValue) null_val = fl_value_new_null();
      return FL_METHOD_RESPONSE(fl_method_success_response_new(null_val));
    }

    if (strcmp(method, "getCapabilities") == 0) {
      return get_capabilities_response();
    }

    if (strcmp(method, "requestNotificationPermission") == 0) {
      g_autoptr(FlValue) res = fl_value_new_bool(TRUE);
      return FL_METHOD_RESPONSE(fl_method_success_response_new(res));
    }

    if (strcmp(method, "enqueue") == 0) {
      LinuxTaskRecord rec = CreateTaskLocked(args);
      ScheduleQueueLocked();
      g_autoptr(FlValue) val = rec.ToFlValue();
      return FL_METHOD_RESPONSE(fl_method_success_response_new(val));
    }

    if (strcmp(method, "enqueueAll") == 0) {
      g_autoptr(FlValue) list = fl_value_new_list();
      FlValue* reqs =
          args ? fl_value_lookup_string(args, "requests") : nullptr;
      if (reqs && fl_value_get_type(reqs) == FL_VALUE_TYPE_LIST) {
        size_t len = fl_value_get_length(reqs);
        for (size_t i = 0; i < len; ++i) {
          LinuxTaskRecord rec =
              CreateTaskLocked(fl_value_get_list_value(reqs, i));
          fl_value_append_take(list, rec.ToFlValue());
        }
        ScheduleQueueLocked();
      }
      return FL_METHOD_RESPONSE(fl_method_success_response_new(list));
    }

    if (strcmp(method, "pause") == 0) {
      std::string id = GetFlString(args, "taskId");
      LinuxTaskRecord* rec = PauseLocked(id);
      ScheduleQueueLocked();
      g_autoptr(FlValue) val = rec ? rec->ToFlValue() : fl_value_new_null();
      return FL_METHOD_RESPONSE(fl_method_success_response_new(val));
    }

    if (strcmp(method, "resume") == 0) {
      std::string id = GetFlString(args, "taskId");
      LinuxTaskRecord* rec = ResumeLocked(id);
      ScheduleQueueLocked();
      g_autoptr(FlValue) val = rec ? rec->ToFlValue() : fl_value_new_null();
      return FL_METHOD_RESPONSE(fl_method_success_response_new(val));
    }

    if (strcmp(method, "cancel") == 0) {
      std::string id = GetFlString(args, "taskId");
      bool del = GetFlBool(args, "deletePartialFile", true);
      LinuxTaskRecord* rec = CancelLocked(id, del);
      ScheduleQueueLocked();
      g_autoptr(FlValue) val = rec ? rec->ToFlValue() : fl_value_new_null();
      return FL_METHOD_RESPONSE(fl_method_success_response_new(val));
    }

    if (strcmp(method, "retry") == 0) {
      std::string id = GetFlString(args, "taskId");
      LinuxTaskRecord* rec = RetryLocked(id);
      ScheduleQueueLocked();
      g_autoptr(FlValue) val = rec ? rec->ToFlValue() : fl_value_new_null();
      return FL_METHOD_RESPONSE(fl_method_success_response_new(val));
    }

    if (strcmp(method, "removeTask") == 0) {
      std::string id = GetFlString(args, "taskId");
      bool del = GetFlBool(args, "deleteFile", false);
      bool ok = RemoveLocked(id, del);
      ScheduleQueueLocked();
      g_autoptr(FlValue) val = fl_value_new_bool(ok);
      return FL_METHOD_RESPONSE(fl_method_success_response_new(val));
    }

    if (strcmp(method, "pauseAll") == 0) {
      std::string group = GetFlString(args, "group");
      g_autoptr(FlValue) list = fl_value_new_list();
      for (auto& kv : tasks_) {
        if (!group.empty() && kv.second.group != group) continue;
        if (kv.second.status == "queued" || kv.second.status == "running") {
          if (LinuxTaskRecord* r = PauseLocked(kv.first)) {
            fl_value_append_take(list, r->ToFlValue());
          }
        }
      }
      ScheduleQueueLocked();
      return FL_METHOD_RESPONSE(fl_method_success_response_new(list));
    }

    if (strcmp(method, "resumeAll") == 0) {
      std::string group = GetFlString(args, "group");
      g_autoptr(FlValue) list = fl_value_new_list();
      for (auto& kv : tasks_) {
        if (!group.empty() && kv.second.group != group) continue;
        if (kv.second.status == "paused") {
          if (LinuxTaskRecord* r = ResumeLocked(kv.first)) {
            fl_value_append_take(list, r->ToFlValue());
          }
        }
      }
      ScheduleQueueLocked();
      return FL_METHOD_RESPONSE(fl_method_success_response_new(list));
    }

    if (strcmp(method, "cancelAll") == 0) {
      std::string group = GetFlString(args, "group");
      bool del = GetFlBool(args, "deletePartialFiles", true);
      g_autoptr(FlValue) list = fl_value_new_list();
      for (auto& kv : tasks_) {
        if (!group.empty() && kv.second.group != group) continue;
        if (kv.second.status == "queued" || kv.second.status == "running" ||
            kv.second.status == "paused") {
          if (LinuxTaskRecord* r = CancelLocked(kv.first, del)) {
            fl_value_append_take(list, r->ToFlValue());
          }
        }
      }
      ScheduleQueueLocked();
      return FL_METHOD_RESPONSE(fl_method_success_response_new(list));
    }

    if (strcmp(method, "clearCompleted") == 0) {
      std::string group = GetFlString(args, "group");
      bool del = GetFlBool(args, "deleteFiles", false);
      int count = 0;
      for (auto it = tasks_.begin(); it != tasks_.end();) {
        if ((group.empty() || it->second.group == group) &&
            it->second.status == "completed") {
          if (del) {
            std::error_code ec;
            fs::remove(it->second.save_path, ec);
          }
          it = tasks_.erase(it);
          count++;
        } else {
          ++it;
        }
      }
      if (count > 0) PersistLocked();
      g_autoptr(FlValue) val = fl_value_new_int(count);
      return FL_METHOD_RESPONSE(fl_method_success_response_new(val));
    }

    if (strcmp(method, "getTask") == 0) {
      std::string id = GetFlString(args, "taskId");
      auto it = tasks_.find(id);
      g_autoptr(FlValue) val =
          (it != tasks_.end()) ? it->second.ToFlValue() : fl_value_new_null();
      return FL_METHOD_RESPONSE(fl_method_success_response_new(val));
    }

    if (strcmp(method, "getAllTasks") == 0) {
      std::string group = GetFlString(args, "group");
      g_autoptr(FlValue) list = fl_value_new_list();
      for (const auto& kv : tasks_) {
        if (!group.empty() && kv.second.group != group) continue;
        fl_value_append_take(list, kv.second.ToFlValue());
      }
      return FL_METHOD_RESPONSE(fl_method_success_response_new(list));
    }

    return FL_METHOD_RESPONSE(fl_method_not_implemented_response_new());
  }

  /** @brief 从工作线程更新任务聚合进度并推送事件 / Updates task progress from worker thread. */
  void UpdateProgressFromWorker(const std::string& task_id,
                                int64_t current_bytes,
                                int64_t total_bytes,
                                double speed_bps,
                                int64_t remaining_ms,
                                bool is_multipart,
                                int chunk_count,
                                int active_chunk_count,
                                const std::vector<ChunkRecord>* chunks = nullptr) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = tasks_.find(task_id);
    if (it == tasks_.end() || it->second.status != "running") return;
    it->second.is_multipart = is_multipart;
    it->second.chunk_count = chunk_count;
    it->second.active_chunk_count = active_chunk_count;
    if (chunks) it->second.chunks = *chunks;
    it->second.downloaded_bytes = current_bytes;
    it->second.total_bytes = total_bytes;
    it->second.progress =
        total_bytes > 0
            ? std::clamp(static_cast<double>(current_bytes) /
                             static_cast<double>(total_bytes),
                         0.0, 1.0)
            : -1.0;
    it->second.bytes_per_second = speed_bps;
    it->second.estimated_remaining_ms = remaining_ms;
    it->second.updated_at_ms = NowMs();
    EmitEventOnMain(it->second);
  }

 private:
  /** @brief 单任务停止与退出清理控制对象 / Per-task worker stop and partial-cleanup control. */
  struct WorkerStopControl {
    /** 是否已请求停止 / Whether stop has been requested. */
    std::atomic<bool> stopped{false};
    /** 退出时是否删除临时文件与分片元数据 / Whether to delete .part and .part.meta on exit. */
    std::atomic<bool> delete_partial_on_exit{false};
  };

  /** @brief 跟踪工作线程及其退出标志 / Tracks a worker thread and its completion flag. */
  struct WorkerThreadEntry {
    /** 工作线程对象 / Worker thread instance. */
    std::thread thread;
    /** 线程结束标志 / Atomic flag set when thread exits. */
    std::shared_ptr<std::atomic<bool>> finished;
  };

  /**
   * @brief 同步磁盘进度至任务记录（优先汇总 .part.meta 避免预分配进度虚高） / Syncs progress from disk prioritizing `.part.meta`.
   * @param r 待同步的任务记录指针 / Pointer to the LinuxTaskRecord to synchronize.
   */
  void SyncDownloadedBytesFromDiskLocked(LinuxTaskRecord* r) {
    if (!r) return;
    fs::path part(r->save_path + ".part");
    fs::path meta(r->save_path + ".part.meta");
    std::error_code ec;
    if (!fs::exists(part, ec)) {
      r->downloaded_bytes = 0;
      r->progress = 0.0;
      r->etag.clear();
      r->last_modified.clear();
      r->is_multipart = false;
      r->chunk_count = 1;
      r->chunks.clear();
      DeleteSidecarFiles(r->save_path);
      return;
    }
    if (fs::exists(meta, ec)) {
      SidecarMetadata sidecar;
      if (ReadSidecarMetadata(r->save_path, &sidecar) &&
          sidecar.IsValidFor(r->url)) {
        int64_t sum = 0;
        for (auto& c : sidecar.chunks) {
          if (c.status == "running") c.status = "paused";
          sum += c.downloaded_bytes;
        }
        r->is_multipart = true;
        r->chunk_count = static_cast<int>(sidecar.chunks.size());
        r->total_bytes = sidecar.total_bytes;
        r->downloaded_bytes = sum;
        r->chunks = sidecar.chunks;
        if (sidecar.total_bytes > 0) {
          r->progress = std::clamp(static_cast<double>(sum) /
                                       static_cast<double>(sidecar.total_bytes),
                                   0.0, 1.0);
        }
        return;
      }
      // 损坏或失配的 .part.meta 严禁回退读取预分配 .part 大小，必须清理并归零
      fs::remove(part, ec);
      DeleteSidecarFiles(r->save_path);
      r->downloaded_bytes = 0;
      r->progress = 0.0;
      r->etag.clear();
      r->last_modified.clear();
      r->is_multipart = false;
      r->chunk_count = 1;
      r->chunks.clear();
      return;
    }
    r->downloaded_bytes = static_cast<int64_t>(fs::file_size(part, ec));
    if (r->total_bytes > 0) {
      r->progress = std::clamp(static_cast<double>(r->downloaded_bytes) /
                                   static_cast<double>(r->total_bytes),
                               0.0, 1.0);
    }
  }

  /**
   * @brief 在持锁状态下创建或重置下载任务并清理旧临时文件 / Creates or resets a download task under mu_.
   * @param args Flutter 通道传入的下载请求参数映射 / Download request arguments FlValue map.
   * @return 创建或重置后的任务快照 / Newly created or reset LinuxTaskRecord snapshot.
   */
  LinuxTaskRecord CreateTaskLocked(FlValue* args) {
    static std::atomic<uint64_t> seq{1};
    std::string url = GetFlString(args, "url");
    std::string task_id = GetFlString(args, "taskId");
    if (task_id.empty()) {
      task_id =
          "linux_dl_" + std::to_string(NowMs()) + "_" + std::to_string(seq++);
    }

    auto stop_it = active_stops_.find(task_id);
    if (stop_it != active_stops_.end()) {
      stop_it->second->delete_partial_on_exit.store(true);
      stop_it->second->stopped.store(true);
    }

    std::error_code ec;
    auto prev_it = tasks_.find(task_id);
    if (prev_it != tasks_.end() && !prev_it->second.save_path.empty()) {
      fs::remove(prev_it->second.save_path + ".part", ec);
      DeleteSidecarFiles(prev_it->second.save_path);
    }

    std::string dir_str = GetFlString(args, "saveDirectory");
    if (dir_str.empty()) dir_str = DefaultDownloadDir();
    fs::path dir_path(dir_str);
    fs::create_directories(dir_path, ec);

    std::string file_name = GetFlString(args, "fileName");
    file_name = file_name.empty() ? InferFileNameFromUrl(url)
                                  : SanitizeFileName(file_name);
    std::string conflict =
        GetFlString(args, "conflictResolution", "overwrite");
    fs::path final_path = ResolveDestinationPath(dir_path, file_name, conflict);
    fs::remove(final_path.string() + ".part", ec);
    DeleteSidecarFiles(final_path.string());

    LinuxTaskRecord rec;
    rec.task_id = task_id;
    rec.url = url;
    rec.save_directory = dir_path.string();
    rec.file_name = final_path.filename().string();
    rec.save_path = final_path.string();
    rec.status = "queued";
    rec.group = GetFlString(args, "group", "default");
    rec.priority = GetFlString(args, "priority", "normal");
    rec.conflict_resolution = conflict;
    rec.method = GetFlString(args, "method", "GET");
    rec.post_body = GetFlString(args, "postBody", "");
    rec.max_retries = static_cast<int>(GetFlInt(args, "maxRetries", 2));
    rec.allow_pause = GetFlBool(args, "allowPause", true);
    rec.supports_resume = rec.allow_pause;
    rec.requires_unmetered_network =
        GetFlBool(args, "requiresUnmeteredNetwork", false);
    rec.expected_checksum = GetFlString(args, "expectedChecksum", "");
    rec.checksum_algorithm =
        GetFlString(args, "checksumAlgorithm", "sha256");
    rec.headers = default_headers_;
    ReadFlStringMap(args, "headers", &rec.headers);
    ReadFlStringMap(args, "metadata", &rec.metadata);

    FlValue* mp_val =
        args ? fl_value_lookup_string(args, "multipartConfig") : nullptr;
    if (mp_val && fl_value_get_type(mp_val) == FL_VALUE_TYPE_MAP) {
      rec.has_multipart_override = true;
      rec.multipart_config = MultipartConfigRecord::FromFlValue(mp_val);
    }
    if (HasFlInt(args, "maxBytesPerSecond")) {
      rec.has_max_bytes_per_second = true;
      rec.max_bytes_per_second =
          std::max<int64_t>(0, GetFlInt(args, "maxBytesPerSecond", 0));
    }
    if (HasFlInt(args, "retryBaseDelayMs")) {
      rec.has_retry_base_delay_ms = true;
      rec.retry_base_delay_ms =
          std::max<int64_t>(100, GetFlInt(args, "retryBaseDelayMs", 500));
    }
    if (HasFlInt(args, "expectedFileSize")) {
      int64_t exp_sz = GetFlInt(args, "expectedFileSize", -1);
      if (exp_sz > 0) {
        rec.has_expected_file_size = true;
        rec.expected_file_size = exp_sz;
        rec.total_bytes = exp_sz;
      }
    }

    FlValue* notify =
        args ? fl_value_lookup_string(args, "notificationConfig") : nullptr;
    if (notify && fl_value_get_type(notify) == FL_VALUE_TYPE_MAP) {
      rec.notify_enabled = GetFlBool(notify, "enabled", true);
      rec.notify_title = GetFlString(notify, "title", "");
    }
    rec.created_at_ms = NowMs();
    rec.updated_at_ms = rec.created_at_ms;

    tasks_[task_id] = rec;
    PersistLocked();
    EmitEventOnMain(rec);
    return rec;
  }

  /**
   * @brief 在持锁状态下暂停指定任务 / Pauses a task under mu_.
   * @param id 目标任务唯一标识符 / Target task identifier.
   * @return 任务记录指针，不存在时返回 nullptr / Pointer to the updated record, or nullptr if not found.
   */
  LinuxTaskRecord* PauseLocked(const std::string& id) {
    auto it = tasks_.find(id);
    if (it == tasks_.end()) return nullptr;
    auto& r = it->second;
    if (r.status != "running" && r.status != "queued") return &r;
    auto st = active_stops_.find(id);
    if (st != active_stops_.end()) {
      st->second->stopped.store(true);
    }
    SyncDownloadedBytesFromDiskLocked(&r);
    r.status = "paused";
    r.bytes_per_second = 0.0;
    r.estimated_remaining_ms = -1;
    r.active_chunk_count = 0;
    r.updated_at_ms = NowMs();
    PersistLocked();
    EmitEventOnMain(r);
    return &r;
  }

  /**
   * @brief 在持锁状态下恢复已暂停或失败的任务 / Resumes a paused or failed task under mu_.
   * @param id 目标任务唯一标识符 / Target task identifier.
   * @return 任务记录指针，不存在时返回 nullptr / Pointer to the updated record, or nullptr if not found.
   */
  LinuxTaskRecord* ResumeLocked(const std::string& id) {
    auto it = tasks_.find(id);
    if (it == tasks_.end()) return nullptr;
    auto& r = it->second;
    if (r.status != "paused" && r.status != "failed") return &r;
    SyncDownloadedBytesFromDiskLocked(&r);
    r.status = "queued";
    r.error_code.clear();
    r.error_message.clear();
    r.active_chunk_count = 0;
    r.updated_at_ms = NowMs();
    PersistLocked();
    EmitEventOnMain(r);
    return &r;
  }

  /**
   * @brief 在持锁状态下取消任务并按需删除临时文件 / Cancels a task under mu_.
   * @param id 目标任务唯一标识符 / Target task identifier.
   * @param del_partial 是否删除 `.part` 与 `.part.meta` 临时文件 / Whether to delete `.part` and `.part.meta` files.
   * @return 任务记录指针，不存在时返回 nullptr / Pointer to the updated record, or nullptr if not found.
   */
  LinuxTaskRecord* CancelLocked(const std::string& id, bool del_partial) {
    auto it = tasks_.find(id);
    if (it == tasks_.end()) return nullptr;
    auto& r = it->second;
    if (r.status == "completed" || r.status == "canceled") return &r;
    auto st = active_stops_.find(id);
    if (st != active_stops_.end()) {
      if (del_partial) {
        st->second->delete_partial_on_exit.store(true);
      }
      st->second->stopped.store(true);
    }
    if (del_partial) {
      std::error_code ec;
      fs::remove(r.save_path + ".part", ec);
      DeleteSidecarFiles(r.save_path);
      r.downloaded_bytes = 0;
      r.progress = 0.0;
      r.is_multipart = false;
      r.chunk_count = 1;
      r.chunks.clear();
    }
    r.status = "canceled";
    r.bytes_per_second = 0.0;
    r.estimated_remaining_ms = -1;
    r.active_chunk_count = 0;
    r.updated_at_ms = NowMs();
    PersistLocked();
    EmitEventOnMain(r);
    return &r;
  }

  /**
   * @brief 在持锁状态下重试任务 / Retries a task under mu_.
   * @param id 目标任务唯一标识符 / Target task identifier.
   * @return 任务记录指针，不存在时返回 nullptr / Pointer to the updated record, or nullptr if not found.
   */
  LinuxTaskRecord* RetryLocked(const std::string& id) {
    auto it = tasks_.find(id);
    if (it == tasks_.end()) return nullptr;
    auto st = active_stops_.find(id);
    if (st != active_stops_.end()) {
      st->second->stopped.store(true);
    }
    auto& r = it->second;
    fs::path part(r.save_path + ".part");
    std::error_code ec;
    if (r.allow_pause && fs::exists(part, ec)) {
      SyncDownloadedBytesFromDiskLocked(&r);
    } else {
      fs::remove(part, ec);
      DeleteSidecarFiles(r.save_path);
      r.downloaded_bytes = 0;
      r.progress = 0.0;
      r.etag.clear();
      r.last_modified.clear();
      r.is_multipart = false;
      r.chunk_count = 1;
      r.chunks.clear();
    }
    r.status = "queued";
    r.retry_count = 0;
    r.error_code.clear();
    r.error_message.clear();
    r.active_chunk_count = 0;
    r.updated_at_ms = NowMs();
    PersistLocked();
    EmitEventOnMain(r);
    return &r;
  }

  /**
   * @brief 在持锁状态下移除任务记录并清理文件 / Removes a task record under mu_.
   * @param id 目标任务唯一标识符 / Target task identifier.
   * @param del_file 是否同时删除最终目标文件 / Whether to also delete the final downloaded file.
   * @return 移除成功返回 true，任务不存在返回 false / True if removed, false if not found.
   */
  bool RemoveLocked(const std::string& id, bool del_file) {
    auto st = active_stops_.find(id);
    if (st != active_stops_.end()) {
      st->second->delete_partial_on_exit.store(true);
      st->second->stopped.store(true);
    }
    auto it = tasks_.find(id);
    if (it == tasks_.end()) return false;
    std::error_code ec;
    fs::remove(it->second.save_path + ".part", ec);
    DeleteSidecarFiles(it->second.save_path);
    if (del_file) fs::remove(it->second.save_path, ec);
    tasks_.erase(it);
    PersistLocked();
    return true;
  }

  /** @brief 回收并 join 已退出的工作线程 / Joins and reaps finished worker threads. */
  void ReapFinishedWorkersLocked() {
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

  /**
   * @brief 安全移除当前活跃停止控制对象 / Removes active stop control if matching.
   * @param task_id 目标任务唯一标识符 / Target task identifier.
   * @param stop_ctrl 当前工作线程持有的停止控制对象 / Stop control owned by the exiting worker.
   */
  void EraseActiveStopLocked(
      const std::string& task_id,
      const std::shared_ptr<WorkerStopControl>& stop_ctrl) {
    auto it = active_stops_.find(task_id);
    if (it != active_stops_.end() && it->second == stop_ctrl) {
      active_stops_.erase(it);
    }
  }

  /** @brief 按优先级调度排队中的任务 / Schedules queued tasks by priority up to concurrency limit. */
  void ScheduleQueueLocked() {
    ReapFinishedWorkersLocked();
    if (shutting_down_.load()) return;
    int avail = max_concurrent_tasks_ - static_cast<int>(active_stops_.size());
    if (avail <= 0) return;
    std::vector<LinuxTaskRecord*> candidates;
    for (auto& kv : tasks_) {
      if (kv.second.status == "queued" &&
          active_stops_.find(kv.first) == active_stops_.end()) {
        candidates.push_back(&kv.second);
      }
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const LinuxTaskRecord* a, const LinuxTaskRecord* b) {
                int pa = PriorityLevel(a->priority);
                int pb = PriorityLevel(b->priority);
                if (pa != pb) return pa > pb;
                return a->created_at_ms < b->created_at_ms;
              });
    int count = std::min<int>(avail, static_cast<int>(candidates.size()));
    for (int i = 0; i < count; ++i) {
      LinuxTaskRecord* r = candidates[i];
      r->status = "running";
      r->updated_at_ms = NowMs();
      EmitEventOnMain(*r);
      auto stop_ctrl = std::make_shared<WorkerStopControl>();
      auto finished_flag = std::make_shared<std::atomic<bool>>(false);
      active_stops_[r->task_id] = stop_ctrl;
      std::string tid = r->task_id;
      worker_threads_.push_back(WorkerThreadEntry{
          std::thread([this, tid, stop_ctrl, finished_flag]() {
            RunWorker(tid, stop_ctrl, finished_flag);
          }),
          finished_flag});
    }
  }

  /**
   * @brief 执行单个任务的完整下载流程（支持 libcurl 多线程分片与无 libcurl 时 CLI 降级）。
   *
   * Executes a task's download lifecycle with libcurl multipart chunking or safe CLI fallback.
   * @param task_id 目标任务唯一标识符 / Target task identifier.
   * @param stop_ctrl 任务停止与临时文件清理控制对象 / Stop and partial-cleanup control object.
   * @param finished_flag 线程退出时置为 true 的原子完成标志 / Atomic completion flag set to true on exit.
   */
  void RunWorker(std::string task_id,
                 std::shared_ptr<WorkerStopControl> stop_ctrl,
                 std::shared_ptr<std::atomic<bool>> finished_flag) {
    std::atomic<bool>* stop_flag = &stop_ctrl->stopped;
    struct ScopedFinish {
      std::shared_ptr<std::atomic<bool>> flag;
      ~ScopedFinish() {
        if (flag) flag->store(true);
      }
    } scoped_finish{finished_flag};

    LinuxTaskRecord snap;
    int64_t interval_ms = 250;
    int connect_ms = 15000;
    int read_ms = 30000;
    std::string user_agent;
    bool check_disk = true;
    int max_redirects = 10;
    MultipartConfigRecord effective_mp;
    {
      std::lock_guard<std::mutex> lock(mu_);
      auto it = tasks_.find(task_id);
      if (it == tasks_.end()) {
        EraseActiveStopLocked(task_id, stop_ctrl);
        return;
      }
      snap = it->second;
      interval_ms = progress_interval_ms_;
      connect_ms = connect_timeout_ms_;
      read_ms = read_timeout_ms_;
      user_agent = user_agent_;
      check_disk = check_disk_space_;
      max_redirects = max_redirects_;
      effective_mp = snap.has_multipart_override ? snap.multipart_config
                                                 : multipart_config_;
    }

    fs::path dest_path(snap.save_path);
    fs::path part_path(snap.save_path + ".part");
    std::error_code ec;
    fs::create_directories(dest_path.parent_path(), ec);

    auto fail_and_return = [&](const std::string& code, const std::string& msg,
                               int http_status, bool recoverable) {
      std::lock_guard<std::mutex> lock(mu_);
      auto it = tasks_.find(task_id);
      if (it != tasks_.end() && it->second.status == "running") {
        it->second.status = "failed";
        it->second.error_code = code;
        it->second.error_message = msg;
        it->second.http_status_code = http_status;
        it->second.error_recoverable = recoverable;
        it->second.active_chunk_count = 0;
        it->second.updated_at_ms = NowMs();
        PersistLocked();
        EmitEventOnMain(it->second);
        SendDesktopNotificationLocked(it->second);
      }
      EraseActiveStopLocked(task_id, stop_ctrl);
      ScheduleQueueLocked();
    };

    if (fs::exists(dest_path, ec)) {
      if (snap.conflict_resolution == "skip") {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = tasks_.find(task_id);
        if (it != tasks_.end() && it->second.status == "running") {
          const int64_t size = static_cast<int64_t>(fs::file_size(dest_path, ec));
          it->second.downloaded_bytes = size;
          it->second.total_bytes = size;
          it->second.progress = 1.0;
          it->second.status = "completed";
          it->second.completed_at_ms = NowMs();
          it->second.updated_at_ms = it->second.completed_at_ms;
          PersistLocked();
          EmitEventOnMain(it->second);
          SendDesktopNotificationLocked(it->second);
        }
        EraseActiveStopLocked(task_id, stop_ctrl);
        ScheduleQueueLocked();
        return;
      } else if (snap.conflict_resolution == "fail") {
        fail_and_return("file_exists", "Destination file already exists", 0,
                        false);
        return;
      }
    }

    if (check_disk && snap.has_expected_file_size &&
        snap.expected_file_size > 0) {
      int64_t existing =
          fs::exists(part_path, ec)
              ? static_cast<int64_t>(fs::file_size(part_path, ec))
              : 0;
      int64_t required = std::max<int64_t>(0, snap.expected_file_size - existing);
      if (!HasEnoughDiskSpace(snap.save_directory, required)) {
        fail_and_return("insufficient_storage", "Insufficient disk space", 0,
                        false);
        return;
      }
    }

    auto task_limiter =
        (snap.has_max_bytes_per_second && snap.max_bytes_per_second > 0)
            ? std::make_unique<BandwidthLimiter>(snap.max_bytes_per_second)
            : nullptr;

    bool ok = false;
    int http_code = 0;
    std::string err_code = "network_error";
    std::string err_msg;
    bool err_recoverable = true;

#if defined(HAVE_LIBCURL)
    static std::once_flag curl_global_init_flag;
    std::call_once(curl_global_init_flag, []() {
      curl_global_init(CURL_GLOBAL_DEFAULT);
    });

    auto build_header_list = [&](const std::map<std::string, std::string>& extra) {
      curl_slist* list = nullptr;
      for (const auto& kv : snap.headers) {
        if (AsciiLower(kv.first) == "user-agent" ||
            AsciiLower(kv.first) == "accept-encoding") {
          continue;
        }
        std::string line = kv.first + ": " + kv.second;
        list = curl_slist_append(list, line.c_str());
      }
      for (const auto& kv : extra) {
        if (AsciiLower(kv.first) == "accept-encoding") continue;
        std::string line = kv.first + ": " + kv.second;
        list = curl_slist_append(list, line.c_str());
      }
      // 在用户头之后强制设置 Accept-Encoding: identity，避免服务端压缩破坏字节范围
      list = curl_slist_append(list, "Accept-Encoding: identity");
      return list;
    };

    auto apply_common_curl = [&](CURL* curl, curl_slist* hdrs) {
      curl_easy_setopt(curl, CURLOPT_URL, snap.url.c_str());
      curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION,
                       max_redirects > 0 ? 1L : 0L);
      curl_easy_setopt(curl, CURLOPT_MAXREDIRS,
                       static_cast<long>(max_redirects));
      curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
      curl_easy_setopt(curl, CURLOPT_USERAGENT, user_agent.c_str());
      curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS,
                       static_cast<long>(connect_ms));
      curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
      curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME,
                       static_cast<long>(std::max(1, read_ms / 1000)));
      if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    };

    auto run_single_stream_curl = [&]() -> bool {
      for (int single_try = 0; single_try < 2; ++single_try) {
        if (!connection_pool_.Acquire(*stop_flag, shutting_down_)) return false;
        int64_t offset = 0;
        fs::path meta_path(snap.save_path + ".part.meta");
        if (fs::exists(meta_path, ec)) {
          // 存在 .part.meta 说明 .part 为分片预分配文件，单流必须先删除并从 0 开始
          fs::remove(part_path, ec);
          DeleteSidecarFiles(snap.save_path);
        } else if (snap.allow_pause && fs::exists(part_path, ec)) {
          offset = static_cast<int64_t>(fs::file_size(part_path, ec));
        }

        struct SingleCtx {
          LinuxDownloaderEngine* engine;
          std::string task_id;
          std::ofstream* ofs;
          int64_t offset;
          int64_t interval_ms;
          int64_t last_emit_ms;
          int64_t last_bytes;
          double smoothed_speed;
          std::atomic<bool>* stop_flag;
          BandwidthLimiter* task_limiter;
        };

        CURL* curl = curl_easy_init();
        bool single_ok = false;
        bool retry_416 = false;
        if (curl) {
          std::ofstream ofs(part_path, std::ios::binary |
                                           (offset > 0 ? std::ios::app
                                                       : std::ios::trunc));
          std::map<std::string, std::string> extra;
          if (offset > 0 && !snap.etag.empty()) extra["If-Range"] = snap.etag;
          curl_slist* hdrs = build_header_list(extra);
          apply_common_curl(curl, hdrs);
          if (snap.method == "POST") {
            curl_easy_setopt(curl, CURLOPT_POST, 1L);
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, snap.post_body.c_str());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE,
                             static_cast<long>(snap.post_body.size()));
          }
          if (offset > 0) {
            curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE,
                             static_cast<curl_off_t>(offset));
          }

          SingleCtx sctx{this,   task_id, &ofs,  offset,           interval_ms,
                         NowMs(), offset,  0.0,   stop_flag,        task_limiter.get()};

          auto write_cb = +[](char* ptr, size_t size, size_t nmemb,
                              void* userdata) -> size_t {
            auto* c = static_cast<SingleCtx*>(userdata);
            if (c->stop_flag->load() || c->engine->shutting_down_.load()) {
              return 0;
            }
            size_t total = size * nmemb;
            c->ofs->write(ptr, static_cast<std::streamsize>(total));
            c->engine->global_bandwidth_limiter_.Consume(
                static_cast<int64_t>(total), *c->stop_flag,
                c->engine->shutting_down_);
            if (c->task_limiter) {
              c->task_limiter->Consume(static_cast<int64_t>(total), *c->stop_flag,
                                       c->engine->shutting_down_);
            }
            return total;
          };
          auto xfer_cb = +[](void* clientp, curl_off_t dltotal, curl_off_t dlnow,
                             curl_off_t, curl_off_t) -> int {
            auto* c = static_cast<SingleCtx*>(clientp);
            if (c->stop_flag->load() || c->engine->shutting_down_.load()) {
              return 1;
            }
            int64_t now = NowMs();
            int64_t elapsed = now - c->last_emit_ms;
            if (elapsed >= c->interval_ms) {
              int64_t cur = c->offset + static_cast<int64_t>(dlnow);
              int64_t tot = dltotal > 0
                                ? (c->offset + static_cast<int64_t>(dltotal))
                                : -1;
              int64_t delta = cur - c->last_bytes;
              double inst = elapsed > 0
                                ? (static_cast<double>(delta) * 1000.0 / elapsed)
                                : 0.0;
              c->smoothed_speed = c->smoothed_speed <= 0.0
                                      ? inst
                                      : (c->smoothed_speed * 0.65 + inst * 0.35);
              int64_t rem =
                  (tot > cur && c->smoothed_speed > 1.0)
                      ? static_cast<int64_t>((tot - cur) * 1000.0 /
                                             c->smoothed_speed)
                      : -1;
              c->engine->UpdateProgressFromWorker(c->task_id, cur, tot,
                                                  c->smoothed_speed, rem, false,
                                                  1, 1);
              c->last_emit_ms = now;
              c->last_bytes = cur;
            }
            return 0;
          };
          curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
          curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sctx);
          curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
          curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xfer_cb);
          curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &sctx);

          CURLcode res = curl_easy_perform(curl);
          long code = 0;
          curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
          http_code = static_cast<int>(code);
          if (http_code == 416 && offset > 0 && single_try == 0) {
            retry_416 = true;
          } else if (res != CURLE_OK) {
            err_code = "network_error";
            err_msg = curl_easy_strerror(res);
            err_recoverable = true;
          } else if (http_code < 200 || http_code >= 300) {
            err_code = "http_error";
            err_msg = "HTTP status " + std::to_string(http_code);
            err_recoverable =
                (http_code == 408 || http_code == 429 ||
                 (http_code >= 500 && http_code <= 599));
          } else {
            single_ok = true;
          }
          curl_slist_free_all(hdrs);
          curl_easy_cleanup(curl);
          ofs.close();
        }
        connection_pool_.Release();
        if (retry_416) {
          fs::remove(part_path, ec);
          DeleteSidecarFiles(snap.save_path);
          continue;
        }
        return single_ok;
      }
      return false;
    };

    auto run_multipart_curl = [&](SidecarMetadata state,
                                  bool allow_reset) -> bool {
      if (check_disk && state.total_bytes > 0) {
        int64_t existing =
            fs::exists(part_path, ec)
                ? static_cast<int64_t>(fs::file_size(part_path, ec))
                : 0;
        int64_t required = std::max<int64_t>(0, state.total_bytes - existing);
        if (!HasEnoughDiskSpace(snap.save_directory, required)) {
          err_code = "insufficient_storage";
          err_msg = "Insufficient disk space";
          err_recoverable = false;
          return false;
        }
      }

      int fd = ::open(part_path.c_str(), O_RDWR | O_CREAT, 0644);
      if (fd < 0) {
        err_code = "disk_error";
        err_msg = "Failed to open partial file";
        err_recoverable = false;
        return false;
      }
      if (effective_mp.preallocate_file && state.total_bytes > 0) {
        struct stat st{};
        if (::fstat(fd, &st) != 0 || st.st_size < state.total_bytes) {
          if (::ftruncate(fd, static_cast<off_t>(state.total_bytes)) != 0) {
            ::close(fd);
            err_code = "disk_error";
            err_msg = "Failed to preallocate file via ftruncate";
            err_recoverable = false;
            return false;
          }
        }
      }

      std::deque<int> pending;
      int64_t initial_dl = 0;
      for (auto& c : state.chunks) {
        initial_dl += c.downloaded_bytes;
        if (!c.IsCompleted()) {
          if (c.status == "running" || c.status == "failed") c.status = "pending";
          pending.push_back(c.index);
        }
      }
      WriteSidecarMetadata(snap.save_path, state);
      UpdateProgressFromWorker(task_id, initial_dl, state.total_bytes, 0.0, -1,
                               true, static_cast<int>(state.chunks.size()), 0,
                               &state.chunks);

      if (pending.empty()) {
        ::fsync(fd);
        ::close(fd);
        return true;
      }

      std::mutex mp_mu;
      std::atomic<int64_t> total_dl{initial_dl};
      std::atomic<int> active_chunks{0};
      std::atomic<bool> abort_mp{false};
      std::atomic<bool> remote_changed{false};
      std::string mp_err_code;
      std::string mp_err_msg;
      int mp_err_http = 0;
      bool mp_err_rec = true;
      int64_t last_emit_ms = NowMs();
      int64_t last_emit_bytes = initial_dl;
      int64_t last_meta_ms = NowMs();
      int64_t last_meta_bytes = initial_dl;
      double smoothed_speed = 0.0;

      int worker_count =
          std::min(effective_mp.threads_per_task, static_cast<int>(pending.size()));
      std::vector<std::thread> chunk_threads;
      chunk_threads.reserve(worker_count);

      for (int w = 0; w < worker_count; ++w) {
        chunk_threads.emplace_back([&]() {
          while (!stop_flag->load() && !shutting_down_.load() &&
                 !abort_mp.load()) {
            int idx = -1;
            {
              std::lock_guard<std::mutex> lk(mp_mu);
              if (pending.empty()) break;
              idx = pending.front();
              pending.pop_front();
              state.chunks[idx].status = "running";
            }
            active_chunks.fetch_add(1);
            ChunkRecord& chunk = state.chunks[idx];
            const int64_t chunk_total = chunk.TotalBytes();
            int chunk_attempt = 0;
            bool chunk_done = false;

            int64_t local_chunk_dl = 0;
            {
              std::lock_guard<std::mutex> lk(mp_mu);
              local_chunk_dl = chunk.downloaded_bytes;
            }

            while (!stop_flag->load() && !shutting_down_.load() &&
                   !abort_mp.load()) {
              if (local_chunk_dl >= chunk_total) {
                chunk_done = true;
                break;
              }
              if (!connection_pool_.Acquire(*stop_flag, shutting_down_,
                                            &abort_mp)) {
                break;
              }

              const int64_t expected_range_start =
                  chunk.start_byte + local_chunk_dl;
              struct ChunkCurlCtx {
                LinuxDownloaderEngine* engine;
                int fd;
                ChunkRecord* chunk;
                int64_t chunk_total;
                int64_t local_chunk_dl;
                int64_t expected_range_start;
                const SidecarMetadata* state;
                const MultipartConfigRecord* mp;
                std::atomic<int64_t>* total_dl;
                std::atomic<int>* active_chunks;
                WorkerStopControl* stop_ctrl;
                std::atomic<bool>* abort_mp;
                std::atomic<bool>* remote_changed;
                std::mutex* mp_mu;
                std::string task_id;
                std::string save_path;
                int64_t interval_ms;
                int64_t* last_emit_ms;
                int64_t* last_emit_bytes;
                int64_t* last_meta_ms;
                int64_t* last_meta_bytes;
                double* smoothed_speed;
                BandwidthLimiter* task_limiter;
                int status_code = 0;
                bool header_ok = true;
                bool saw_valid_content_range = false;
                bool write_failed = false;
              };

              ChunkCurlCtx cctx{this,
                                fd,
                                &chunk,
                                chunk_total,
                                local_chunk_dl,
                                expected_range_start,
                                &state,
                                &effective_mp,
                                &total_dl,
                                &active_chunks,
                                stop_ctrl.get(),
                                &abort_mp,
                                &remote_changed,
                                &mp_mu,
                                task_id,
                                snap.save_path,
                                interval_ms,
                                &last_emit_ms,
                                &last_emit_bytes,
                                &last_meta_ms,
                                &last_meta_bytes,
                                &smoothed_speed,
                                task_limiter.get()};

              CURL* curl = curl_easy_init();
              bool retry_chunk = false;
              std::string c_err = "network_error";
              std::string c_msg = "Chunk download failed";
              int c_http = 0;
              bool c_rec = true;

              if (curl) {
                std::map<std::string, std::string> extra;
                if (effective_mp.validate_range_consistency) {
                  const std::string validator =
                      !state.etag.empty() ? state.etag : state.last_modified;
                  if (!validator.empty()) extra["If-Range"] = validator;
                }
                curl_slist* hdrs = build_header_list(extra);
                apply_common_curl(curl, hdrs);

                std::string range_val =
                    std::to_string(expected_range_start) + "-" +
                    std::to_string(chunk.end_byte);
                curl_easy_setopt(curl, CURLOPT_RANGE, range_val.c_str());

                auto header_cb = +[](char* buffer, size_t size, size_t nitems,
                                     void* userdata) -> size_t {
                  auto* c = static_cast<ChunkCurlCtx*>(userdata);
                  size_t total = size * nitems;
                  std::string line(buffer, total);
                  if (line.rfind("HTTP/", 0) == 0) {
                    std::istringstream iss(line);
                    std::string proto;
                    int st = 0;
                    iss >> proto >> st;
                    c->status_code = st;
                    c->saw_valid_content_range = false;
                    if (st == 200 ||
                        (st == 416 && c->mp->validate_range_consistency)) {
                      c->remote_changed->store(true);
                      c->abort_mp->store(true);
                      c->header_ok = false;
                    } else if (st >= 300 && st < 400) {
                      c->header_ok = true;
                    } else if (st != 206) {
                      c->header_ok = false;
                    } else {
                      c->header_ok = true;
                    }
                  } else {
                    auto colon = line.find(':');
                    if (colon != std::string::npos) {
                      std::string key = AsciiLower(Trim(line.substr(0, colon)));
                      std::string val = Trim(line.substr(colon + 1));
                      if (key == "content-range" && c->status_code == 206) {
                        int64_t cr_start = -1;
                        int64_t cr_end = -1;
                        int64_t cr_total = -1;
                        if (ParseContentRange(val, &cr_start, &cr_end,
                                              &cr_total) &&
                            cr_start == c->expected_range_start &&
                            (cr_total <= 0 ||
                             cr_total == c->state->total_bytes)) {
                          c->saw_valid_content_range = true;
                        } else {
                          c->remote_changed->store(true);
                          c->abort_mp->store(true);
                          c->header_ok = false;
                        }
                      } else if (c->mp->validate_range_consistency) {
                        if (key == "etag" && !c->state->etag.empty() &&
                            !val.empty() && val != c->state->etag) {
                          c->remote_changed->store(true);
                          c->abort_mp->store(true);
                          c->header_ok = false;
                        } else if (key == "last-modified" &&
                                   c->state->etag.empty() &&
                                   !c->state->last_modified.empty() &&
                                   !val.empty() &&
                                   val != c->state->last_modified) {
                          c->remote_changed->store(true);
                          c->abort_mp->store(true);
                          c->header_ok = false;
                        }
                      }
                    }
                  }
                  return total;
                };

                auto write_cb = +[](char* ptr, size_t size, size_t nmemb,
                                    void* userdata) -> size_t {
                  auto* c = static_cast<ChunkCurlCtx*>(userdata);
                  if (c->stop_ctrl->stopped.load() ||
                      c->engine->shutting_down_.load() ||
                      c->abort_mp->load() || !c->header_ok ||
                      c->status_code != 206) {
                    return 0;
                  }
                  if (!c->saw_valid_content_range) {
                    c->remote_changed->store(true);
                    c->abort_mp->store(true);
                    c->header_ok = false;
                    return 0;
                  }
                  size_t total = size * nmemb;
                  int64_t rem = c->chunk_total - c->local_chunk_dl;
                  if (rem <= 0) return total;
                  size_t to_write = static_cast<size_t>(
                      std::min<int64_t>(static_cast<int64_t>(total), rem));
                  int64_t write_offset =
                      c->chunk->start_byte + c->local_chunk_dl;
                  if (!PwriteAll(c->fd, ptr, to_write, write_offset)) {
                    c->write_failed = true;
                    return 0;
                  }
                  c->local_chunk_dl += static_cast<int64_t>(to_write);
                  int64_t tot_now =
                      c->total_dl->fetch_add(static_cast<int64_t>(to_write)) +
                      static_cast<int64_t>(to_write);
                  c->engine->global_bandwidth_limiter_.Consume(
                      static_cast<int64_t>(to_write), c->stop_ctrl->stopped,
                      c->engine->shutting_down_, c->abort_mp);
                  if (c->task_limiter) {
                    c->task_limiter->Consume(static_cast<int64_t>(to_write),
                                             c->stop_ctrl->stopped,
                                             c->engine->shutting_down_,
                                             c->abort_mp);
                  }

                  int64_t now = NowMs();
                  bool do_emit = false;
                  bool do_meta = false;
                  std::vector<ChunkRecord> snap_chunks;
                  double speed = 0.0;
                  {
                    std::lock_guard<std::mutex> lk(*c->mp_mu);
                    c->chunk->downloaded_bytes = c->local_chunk_dl;
                    int64_t elapsed = now - *c->last_emit_ms;
                    if (elapsed >= c->interval_ms) {
                      int64_t delta = tot_now - *c->last_emit_bytes;
                      double inst =
                          elapsed > 0
                              ? (static_cast<double>(delta) * 1000.0 / elapsed)
                              : 0.0;
                      *c->smoothed_speed =
                          *c->smoothed_speed <= 0.0
                              ? inst
                              : (*c->smoothed_speed * 0.65 + inst * 0.35);
                      speed = *c->smoothed_speed;
                      *c->last_emit_ms = now;
                      *c->last_emit_bytes = tot_now;
                      snap_chunks = c->state->chunks;
                      do_emit = true;
                    }
                    if (!c->stop_ctrl->delete_partial_on_exit.load() &&
                        (now - *c->last_meta_ms >= 1000 ||
                         tot_now - *c->last_meta_bytes >= 512 * 1024)) {
                      *c->last_meta_ms = now;
                      *c->last_meta_bytes = tot_now;
                      do_meta = true;
                    }
                  }
                  if (do_meta && !c->stop_ctrl->delete_partial_on_exit.load()) {
                    std::lock_guard<std::mutex> lk(*c->mp_mu);
                    if (!c->stop_ctrl->delete_partial_on_exit.load()) {
                      WriteSidecarMetadata(c->save_path, *c->state);
                    }
                  }
                  if (do_emit) {
                    int64_t rem_ms =
                        (c->state->total_bytes > tot_now && speed > 1.0)
                            ? static_cast<int64_t>(
                                  (c->state->total_bytes - tot_now) * 1000.0 /
                                  speed)
                            : -1;
                    c->engine->UpdateProgressFromWorker(
                        c->task_id, tot_now, c->state->total_bytes, speed,
                        rem_ms, true, static_cast<int>(snap_chunks.size()),
                        c->active_chunks->load(), &snap_chunks);
                  }
                  return total;
                };

                auto xfer_cb = +[](void* clientp, curl_off_t, curl_off_t,
                                   curl_off_t, curl_off_t) -> int {
                  auto* c = static_cast<ChunkCurlCtx*>(clientp);
                  return (c->stop_ctrl->stopped.load() ||
                          c->engine->shutting_down_.load() ||
                          c->abort_mp->load())
                             ? 1
                             : 0;
                };

                curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header_cb);
                curl_easy_setopt(curl, CURLOPT_HEADERDATA, &cctx);
                curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
                curl_easy_setopt(curl, CURLOPT_WRITEDATA, &cctx);
                curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
                curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xfer_cb);
                curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &cctx);

                CURLcode res = curl_easy_perform(curl);
                local_chunk_dl = cctx.local_chunk_dl;
                long code = 0;
                curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
                c_http = static_cast<int>(code);
                if (cctx.write_failed) {
                  c_err = "disk_error";
                  c_msg = "pwrite failed on chunk";
                  c_rec = false;
                } else if (cctx.remote_changed->load()) {
                  // handled below
                } else if (res == CURLE_OK && c_http == 206 &&
                           local_chunk_dl >= chunk_total) {
                  chunk_done = true;
                } else if (c_http != 0 && c_http != 206) {
                  c_err = "http_error";
                  c_msg = "Chunk HTTP " + std::to_string(c_http);
                  c_rec = (c_http == 408 || c_http == 429 ||
                           (c_http >= 500 && c_http <= 599));
                  retry_chunk = c_rec;
                } else {
                  c_err = "network_error";
                  c_msg = (res != CURLE_OK) ? curl_easy_strerror(res)
                                            : "Premature EOF on chunk";
                  retry_chunk = true;
                }
                curl_slist_free_all(hdrs);
                curl_easy_cleanup(curl);
              }
              connection_pool_.Release();

              if (chunk_done || remote_changed.load() || stop_flag->load() ||
                  shutting_down_.load() || abort_mp.load()) {
                break;
              }
              if (retry_chunk && chunk_attempt < effective_mp.chunk_max_retries) {
                ++chunk_attempt;
                {
                  std::lock_guard<std::mutex> lk(mp_mu);
                  chunk.retry_count = chunk_attempt;
                }
                int64_t delay_ms = std::min(
                    effective_mp.retry_max_delay_ms,
                    effective_mp.retry_base_delay_ms *
                        (1LL << std::min(chunk_attempt - 1, 10)));
                SleepInterruptibly(delay_ms, *stop_flag, shutting_down_,
                                   &abort_mp);
              } else {
                std::lock_guard<std::mutex> lk(mp_mu);
                if (mp_err_code.empty()) {
                  mp_err_code = c_err;
                  mp_err_msg = c_msg;
                  mp_err_http = c_http;
                  mp_err_rec = c_rec;
                }
                abort_mp.store(true);
                break;
              }
            }

            active_chunks.fetch_sub(1);
            {
              std::lock_guard<std::mutex> lk(mp_mu);
              chunk.downloaded_bytes = local_chunk_dl;
              if (chunk_done) {
                chunk.status = "completed";
              } else if (stop_flag->load() || shutting_down_.load()) {
                chunk.status = "paused";
              } else {
                chunk.status = "failed";
              }
              if (!stop_ctrl->delete_partial_on_exit.load() &&
                  !remote_changed.load()) {
                WriteSidecarMetadata(snap.save_path, state);
              }
            }
          }
        });
      }

      // 必须等待所有分片线程退出后再关闭 fd / Join all chunk threads before closing fd
      for (auto& t : chunk_threads) {
        if (t.joinable()) t.join();
      }
      ::fsync(fd);
      ::close(fd);

      if (stop_flag->load() || shutting_down_.load()) {
        if (stop_ctrl->delete_partial_on_exit.load()) {
          fs::remove(part_path, ec);
          DeleteSidecarFiles(snap.save_path);
        } else {
          WriteSidecarMetadata(snap.save_path, state);
        }
        return false;
      }
      if (remote_changed.load()) {
        fs::remove(part_path, ec);
        DeleteSidecarFiles(snap.save_path);
        {
          std::lock_guard<std::mutex> lock(mu_);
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
          return run_single_stream_curl();
        }
        err_code = "etag_mismatch";
        err_msg = "Remote file changed during multipart download";
        err_recoverable = false;
        return false;
      }
      if (!mp_err_code.empty()) {
        err_code = mp_err_code;
        err_msg = mp_err_msg;
        http_code = mp_err_http;
        err_recoverable = mp_err_rec;
        return false;
      }
      return true;
    };

    const bool can_multipart =
        effective_mp.enabled && effective_mp.threads_per_task > 1 &&
        (snap.method == "GET" || snap.method == "get");
    const int64_t task_retry_base =
        snap.has_retry_base_delay_ms ? snap.retry_base_delay_ms
                                     : effective_mp.retry_base_delay_ms;

    for (int attempt = 0; attempt <= snap.max_retries && !stop_flag->load() &&
                          !shutting_down_.load();
         ++attempt) {
      ok = false;
      http_code = 0;
      err_code = "network_error";
      err_msg.clear();
      err_recoverable = true;

      if (!can_multipart) {
        ok = run_single_stream_curl();
      } else {
        SidecarMetadata resumed;
        if (snap.allow_pause && fs::exists(part_path, ec) &&
            ReadSidecarMetadata(snap.save_path, &resumed) &&
            resumed.IsValidFor(snap.url)) {
          ok = run_multipart_curl(std::move(resumed), true);
        } else {
          // 探测服务端 Range 能力 / Probe server Range support
          struct ProbeHdrCtx {
            LinuxDownloaderEngine* engine = nullptr;
            std::string task_id;
            std::string save_dir;
            std::string save_path;
            fs::path part_path;
            bool check_disk = true;
            int status_code = 0;
            std::string content_range;
            std::string accept_ranges;
            std::string etag;
            std::string last_modified;
            int64_t content_length = -1;
            std::ofstream* stream_reuse_ofs = nullptr;
            bool reuse_200 = false;
            bool disk_space_error = false;
            bool write_error = false;
            bool fallback_allowed = true;
            std::atomic<bool>* stop_flag = nullptr;
            BandwidthLimiter* task_limiter = nullptr;
            int64_t interval_ms = 250;
            int64_t downloaded = 0;
            int64_t last_emit_ms = 0;
            int64_t last_emit_bytes = 0;
            double smoothed_speed = 0.0;
          };

          bool use_mp = false;
          int64_t probed_total = -1;
          std::string probed_etag;
          std::string probed_lm;
          bool hard_fail = false;
          bool reused_200_completed = false;

          if (effective_mp.probe_strategy == "headFirst" ||
              effective_mp.probe_strategy == "headOnly") {
            if (connection_pool_.Acquire(*stop_flag, shutting_down_)) {
              CURL* curl = curl_easy_init();
              if (curl) {
                curl_slist* hdrs = build_header_list({});
                apply_common_curl(curl, hdrs);
                curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
                ProbeHdrCtx pctx;
                auto hcb = +[](char* buf, size_t sz, size_t n, void* ud) -> size_t {
                  auto* p = static_cast<ProbeHdrCtx*>(ud);
                  std::string line(buf, sz * n);
                  if (line.rfind("HTTP/", 0) == 0) {
                    p->accept_ranges.clear();
                    p->etag.clear();
                    p->last_modified.clear();
                    p->content_length = -1;
                    return sz * n;
                  }
                  auto colon = line.find(':');
                  if (colon != std::string::npos) {
                    std::string k = AsciiLower(Trim(line.substr(0, colon)));
                    std::string v = Trim(line.substr(colon + 1));
                    if (k == "accept-ranges") p->accept_ranges = AsciiLower(v);
                    else if (k == "etag") p->etag = v;
                    else if (k == "last-modified") p->last_modified = v;
                    else if (k == "content-length") {
                      try { p->content_length = std::stoll(v); } catch (...) {}
                    }
                  }
                  return sz * n;
                };
                curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, hcb);
                curl_easy_setopt(curl, CURLOPT_HEADERDATA, &pctx);
                CURLcode res = curl_easy_perform(curl);
                long code = 0;
                curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
                if (res == CURLE_OK && code >= 200 && code < 300 &&
                    pctx.accept_ranges.find("bytes") != std::string::npos &&
                    pctx.content_length > 0) {
                  use_mp = true;
                  probed_total = pctx.content_length;
                  probed_etag = pctx.etag;
                  probed_lm = pctx.last_modified;
                }
                curl_slist_free_all(hdrs);
                curl_easy_cleanup(curl);
              }
              connection_pool_.Release();
            }
            if (!use_mp && effective_mp.probe_strategy == "headOnly" &&
                !effective_mp.fallback_to_single_stream) {
              hard_fail = true;
              err_code = "multipart_not_supported";
              err_msg = "Server HEAD probe does not support multipart ranges";
              err_recoverable = false;
            }
          }

          if (!use_mp && !hard_fail &&
              effective_mp.probe_strategy != "headOnly") {
            if (connection_pool_.Acquire(*stop_flag, shutting_down_)) {
              CURL* curl = curl_easy_init();
              if (curl) {
                curl_slist* hdrs = build_header_list({});
                apply_common_curl(curl, hdrs);
                curl_easy_setopt(curl, CURLOPT_RANGE, "0-0");

                std::ofstream reuse_ofs;
                ProbeHdrCtx pctx;
                pctx.engine = this;
                pctx.task_id = task_id;
                pctx.save_dir = snap.save_directory;
                pctx.save_path = snap.save_path;
                pctx.part_path = part_path;
                pctx.check_disk = check_disk;
                pctx.stream_reuse_ofs = &reuse_ofs;
                pctx.fallback_allowed = effective_mp.fallback_to_single_stream;
                pctx.stop_flag = stop_flag;
                pctx.task_limiter = task_limiter.get();
                pctx.interval_ms = interval_ms;
                pctx.last_emit_ms = NowMs();

                auto hcb = +[](char* buf, size_t sz, size_t n, void* ud) -> size_t {
                  auto* p = static_cast<ProbeHdrCtx*>(ud);
                  std::string line(buf, sz * n);
                  if (line.rfind("HTTP/", 0) == 0) {
                    std::istringstream iss(line);
                    std::string proto;
                    iss >> proto >> p->status_code;
                    p->content_range.clear();
                    p->etag.clear();
                    p->last_modified.clear();
                    p->content_length = -1;
                  } else {
                    auto colon = line.find(':');
                    if (colon != std::string::npos) {
                      std::string k = AsciiLower(Trim(line.substr(0, colon)));
                      std::string v = Trim(line.substr(colon + 1));
                      if (k == "content-range") p->content_range = v;
                      else if (k == "etag") p->etag = v;
                      else if (k == "last-modified") p->last_modified = v;
                      else if (k == "content-length") {
                        try { p->content_length = std::stoll(v); } catch (...) {}
                      }
                    }
                  }
                  return sz * n;
                };
                auto wcb = +[](char* ptr, size_t sz, size_t n, void* ud) -> size_t {
                  auto* p = static_cast<ProbeHdrCtx*>(ud);
                  if ((p->stop_flag && p->stop_flag->load()) ||
                      (p->engine && p->engine->shutting_down_.load())) {
                    return 0;
                  }
                  if (p->status_code == 200) {
                    if (!p->fallback_allowed) return 0;
                    if (!p->reuse_200) {
                      if (p->check_disk && p->content_length > 0 &&
                          !HasEnoughDiskSpace(p->save_dir, p->content_length)) {
                        p->disk_space_error = true;
                        return 0;
                      }
                      DeleteSidecarFiles(p->save_path);
                      p->stream_reuse_ofs->open(
                          p->part_path, std::ios::binary | std::ios::trunc);
                      if (!p->stream_reuse_ofs->is_open()) {
                        p->write_error = true;
                        return 0;
                      }
                      p->reuse_200 = true;
                    }
                    const size_t total = sz * n;
                    p->stream_reuse_ofs->write(
                        ptr, static_cast<std::streamsize>(total));
                    if (!p->stream_reuse_ofs->good()) {
                      p->write_error = true;
                      return 0;
                    }
                    p->downloaded += static_cast<int64_t>(total);
                    if (p->engine) {
                      p->engine->global_bandwidth_limiter_.Consume(
                          static_cast<int64_t>(total), *p->stop_flag,
                          p->engine->shutting_down_);
                    }
                    if (p->task_limiter) {
                      p->task_limiter->Consume(static_cast<int64_t>(total),
                                               *p->stop_flag,
                                               p->engine->shutting_down_);
                    }
                    int64_t now = NowMs();
                    int64_t elapsed = now - p->last_emit_ms;
                    if (p->engine && elapsed >= p->interval_ms) {
                      int64_t delta = p->downloaded - p->last_emit_bytes;
                      double inst = elapsed > 0
                                        ? (static_cast<double>(delta) * 1000.0 /
                                           elapsed)
                                        : 0.0;
                      p->smoothed_speed =
                          p->smoothed_speed <= 0.0
                              ? inst
                              : (p->smoothed_speed * 0.65 + inst * 0.35);
                      int64_t rem =
                          (p->content_length > p->downloaded &&
                           p->smoothed_speed > 1.0)
                              ? static_cast<int64_t>(
                                    (p->content_length - p->downloaded) *
                                    1000.0 / p->smoothed_speed)
                              : -1;
                      p->engine->UpdateProgressFromWorker(
                          p->task_id, p->downloaded, p->content_length,
                          p->smoothed_speed, rem, false, 1, 1);
                      p->last_emit_ms = now;
                      p->last_emit_bytes = p->downloaded;
                    }
                  }
                  return sz * n;
                };

                curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, hcb);
                curl_easy_setopt(curl, CURLOPT_HEADERDATA, &pctx);
                curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, wcb);
                curl_easy_setopt(curl, CURLOPT_WRITEDATA, &pctx);

                CURLcode res = curl_easy_perform(curl);
                if (reuse_ofs.is_open()) reuse_ofs.close();
                long code = 0;
                curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
                http_code = static_cast<int>(code);

                if (pctx.disk_space_error) {
                  hard_fail = true;
                  err_code = "insufficient_storage";
                  err_msg = "Insufficient disk space";
                  err_recoverable = false;
                } else if (pctx.write_error) {
                  hard_fail = true;
                  err_code = "disk_error";
                  err_msg = "Failed to write reused 200 stream";
                  err_recoverable = false;
                } else if (http_code == 206) {
                  probed_total = ParseTotalFromContentRange(pctx.content_range);
                  probed_etag = pctx.etag;
                  probed_lm = pctx.last_modified;
                  if (probed_total > 0) {
                    use_mp = true;
                  } else if (!effective_mp.fallback_to_single_stream) {
                    hard_fail = true;
                    err_code = "multipart_not_supported";
                    err_msg = "Server returned 206 without total length";
                    err_recoverable = false;
                  }
                } else if (http_code == 200) {
                  if (!effective_mp.fallback_to_single_stream) {
                    hard_fail = true;
                    err_code = "multipart_not_supported";
                    err_msg = "Server ignored Range header and returned 200";
                    err_recoverable = false;
                  } else if (res == CURLE_OK) {
                    reused_200_completed = true;
                  } else {
                    hard_fail = true;
                    err_code = "network_error";
                    err_msg = curl_easy_strerror(res);
                    err_recoverable = true;
                  }
                } else if (http_code == 0 && res != CURLE_OK) {
                  hard_fail = true;
                  err_code = "network_error";
                  err_msg = curl_easy_strerror(res);
                  err_recoverable = true;
                } else if (http_code != 416) {
                  hard_fail = true;
                  err_code = "http_error";
                  err_msg = "HTTP status " + std::to_string(http_code);
                  err_recoverable =
                      (http_code == 408 || http_code == 429 ||
                       (http_code >= 500 && http_code <= 599));
                } else if (!effective_mp.fallback_to_single_stream) {
                  hard_fail = true;
                  err_code = "multipart_not_supported";
                  err_msg = "HTTP 416 Range Not Satisfiable";
                  err_recoverable = false;
                }
                curl_slist_free_all(hdrs);
                curl_easy_cleanup(curl);
              }
              connection_pool_.Release();
            }
          }

          if (hard_fail) {
            ok = false;
          } else if (reused_200_completed) {
            ok = true;
          } else if (use_mp && probed_total >= effective_mp.min_file_size_bytes) {
            auto planned = PlanChunks(probed_total, effective_mp);
            if (planned.size() >= 2) {
              SidecarMetadata state;
              state.version = 1;
              state.url = snap.url;
              state.total_bytes = probed_total;
              state.etag = probed_etag;
              state.last_modified = probed_lm;
              state.chunks = std::move(planned);
              ok = run_multipart_curl(std::move(state), true);
            } else {
              ok = run_single_stream_curl();
            }
          } else {
            ok = run_single_stream_curl();
          }
        }
      }

      if (ok || !err_recoverable || attempt >= snap.max_retries ||
          stop_flag->load() || shutting_down_.load()) {
        break;
      }
      {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = tasks_.find(task_id);
        if (it != tasks_.end() && it->second.status == "running") {
          it->second.retry_count = attempt + 1;
          it->second.updated_at_ms = NowMs();
          EmitEventOnMain(it->second);
        }
      }
      int64_t delay_ms = std::min(
          effective_mp.retry_max_delay_ms,
          task_retry_base * (1LL << std::min(attempt, 10)));
      SleepInterruptibly(delay_ms, *stop_flag, shutting_down_);
    }
#else
    int64_t offset =
        (snap.allow_pause && fs::exists(part_path, ec))
            ? static_cast<int64_t>(fs::file_size(part_path, ec))
            : 0;
    std::ostringstream cmd;
    cmd << "curl -sS -L --connect-timeout " << (connect_ms / 1000);
    if (offset > 0) cmd << " -C " << offset;
    cmd << " -o \"" << part_path.string() << "\" \"" << snap.url << "\"";
    int rc = std::system(cmd.str().c_str());
    ok = (rc == 0);
    if (!ok) err_msg = "curl transfer failed";
#endif

    if (stop_flag->load() || shutting_down_.load()) {
      if (stop_ctrl->delete_partial_on_exit.load()) {
        fs::remove(part_path, ec);
        DeleteSidecarFiles(snap.save_path);
      }
      std::lock_guard<std::mutex> lock(mu_);
      EraseActiveStopLocked(task_id, stop_ctrl);
      ScheduleQueueLocked();
      return;
    }

    if (ok && snap.has_expected_file_size && snap.expected_file_size > 0) {
      int64_t actual =
          fs::exists(part_path, ec)
              ? static_cast<int64_t>(fs::file_size(part_path, ec))
              : 0;
      if (actual != snap.expected_file_size) {
        fs::remove(part_path, ec);
        DeleteSidecarFiles(snap.save_path);
        fail_and_return("size_mismatch", "Downloaded file size mismatch", 0,
                        false);
        return;
      }
    }

    std::string computed_checksum;
    bool checksum_mismatch = false;
    if (ok && !snap.expected_checksum.empty()) {
      computed_checksum =
          ComputeFileChecksumGlib(part_path, snap.checksum_algorithm);
      if (computed_checksum != AsciiLower(snap.expected_checksum)) {
        checksum_mismatch = true;
      }
    }

    if (stop_flag->load() || shutting_down_.load()) {
      if (stop_ctrl->delete_partial_on_exit.load()) {
        fs::remove(part_path, ec);
        DeleteSidecarFiles(snap.save_path);
      }
      std::lock_guard<std::mutex> lock(mu_);
      EraseActiveStopLocked(task_id, stop_ctrl);
      ScheduleQueueLocked();
      return;
    }

    std::lock_guard<std::mutex> lock(mu_);
    auto it = tasks_.find(task_id);
    if (it == tasks_.end() || it->second.status != "running") {
      EraseActiveStopLocked(task_id, stop_ctrl);
      ScheduleQueueLocked();
      return;
    }
    if (ok) {
      if (!snap.expected_checksum.empty()) {
        it->second.computed_checksum = computed_checksum;
        if (checksum_mismatch) {
          fs::remove(part_path, ec);
          DeleteSidecarFiles(snap.save_path);
          it->second.status = "failed";
          it->second.error_code = "checksum_mismatch";
          it->second.error_message = "Checksum mismatch";
          it->second.error_recoverable = false;
          it->second.active_chunk_count = 0;
          it->second.updated_at_ms = NowMs();
          PersistLocked();
          EmitEventOnMain(it->second);
          SendDesktopNotificationLocked(it->second);
          EraseActiveStopLocked(task_id, stop_ctrl);
          ScheduleQueueLocked();
          return;
        }
      }
      std::error_code rm_ec;
      fs::remove(dest_path, rm_ec);
      std::error_code rn_ec;
      fs::rename(part_path, dest_path, rn_ec);
      if (rn_ec) {
        it->second.status = "failed";
        it->second.error_code = "storage_error";
        it->second.error_message = "Failed to move completed file into place";
        it->second.http_status_code = 0;
        it->second.error_recoverable = false;
        it->second.active_chunk_count = 0;
        it->second.updated_at_ms = NowMs();
        PersistLocked();
        EmitEventOnMain(it->second);
        SendDesktopNotificationLocked(it->second);
        EraseActiveStopLocked(task_id, stop_ctrl);
        ScheduleQueueLocked();
        return;
      }
      DeleteSidecarFiles(snap.save_path);
      int64_t final_sz =
          fs::exists(dest_path, ec)
              ? static_cast<int64_t>(fs::file_size(dest_path, ec))
              : 0;
      it->second.downloaded_bytes = final_sz;
      it->second.total_bytes = final_sz;
      it->second.progress = 1.0;
      it->second.bytes_per_second = 0.0;
      it->second.estimated_remaining_ms = 0;
      it->second.active_chunk_count = 0;
      for (auto& c : it->second.chunks) {
        c.downloaded_bytes = c.TotalBytes();
        c.status = "completed";
      }
      it->second.status = "completed";
      it->second.updated_at_ms = NowMs();
      it->second.completed_at_ms = it->second.updated_at_ms;
    } else {
      it->second.status = "failed";
      it->second.error_code = err_code;
      it->second.error_message = err_msg;
      it->second.http_status_code = http_code;
      it->second.error_recoverable = err_recoverable;
      it->second.active_chunk_count = 0;
      it->second.updated_at_ms = NowMs();
    }
    PersistLocked();
    EmitEventOnMain(it->second);
    SendDesktopNotificationLocked(it->second);
    EraseActiveStopLocked(task_id, stop_ctrl);
    ScheduleQueueLocked();
  }

  /**
   * @brief 通过 notify-send 异步发送 Linux 桌面完成或失败通知 / Asynchronously sends a Linux desktop notification via notify-send.
   * @param rec 触发通知的任务记录快照 / Task record snapshot triggering the notification.
   */
  void SendDesktopNotificationLocked(const LinuxTaskRecord& rec) {
    if (!enable_notifications_ || !rec.notify_enabled) return;
    std::string title =
        rec.notify_title.empty() ? rec.file_name : rec.notify_title;
    std::string body = (rec.status == "completed")
                           ? ("Download complete: " + rec.file_name)
                           : ("Download failed: " + rec.file_name);
    gchar* notify_bin = g_find_program_in_path("notify-send");
    if (notify_bin) {
      gchar* argv[] = {notify_bin, const_cast<char*>(title.c_str()),
                       const_cast<char*>(body.c_str()), nullptr};
      g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr,
                    nullptr, nullptr, nullptr);
      g_free(notify_bin);
    }
  }

  /**
   * @brief 将任务快照序列化并投递至 GTK 主线程派发 / Marshals a task snapshot onto the GTK main loop for EventChannel delivery.
   * @param rec 待推送的任务记录快照 / Task record snapshot to emit.
   */
  void EmitEventOnMain(const LinuxTaskRecord& rec) {
    FlValue* val = rec.ToFlValue();
    g_idle_add(
        +[](gpointer data) -> gboolean {
          FlValue* v = static_cast<FlValue*>(data);
          LinuxDownloaderEngine::Instance().SendEventValue(v);
          fl_value_unref(v);
          return G_SOURCE_REMOVE;
        },
        val);
  }

  /**
   * @brief 在 GTK 主线程向已注册的 EventChannel 发送事件载荷 / Sends an FlValue payload to the active Flutter EventChannel on the GTK main thread.
   * @param v 待发送的 FlValue 事件载荷 / FlValue event payload to send.
   */
  void SendEventValue(FlValue* v) {
    std::lock_guard<std::mutex> lock(mu_);
    if (plugin_ && plugin_->event_channel && plugin_->event_listening) {
      fl_event_channel_send(plugin_->event_channel, v, nullptr, nullptr);
    }
  }

  void PersistLocked() {
    const std::string store_path = TaskStorePath();
    const fs::path dest_path(store_path);
    const fs::path tmp_path(store_path + ".tmp");
    std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return;
    for (const auto& kv : tasks_) {
      const auto& r = kv.second;
      ofs << r.task_id << "\t" << r.url << "\t" << r.save_directory << "\t"
          << r.file_name << "\t" << r.save_path << "\t" << r.status << "\t"
          << r.group << "\t" << r.priority << "\t" << r.downloaded_bytes << "\t"
          << r.total_bytes << "\t" << r.created_at_ms << "\t" << r.updated_at_ms
          << "\n";
    }
    ofs.flush();
    const bool write_ok = ofs.good();
    ofs.close();
    std::error_code ec;
    if (!write_ok) {
      fs::remove(tmp_path, ec);
      return;
    }
    fs::rename(tmp_path, dest_path, ec);
    if (ec) {
      fs::remove(tmp_path, ec);
    }
  }

  void LoadPersistedLocked() {
    std::ifstream ifs(TaskStorePath());
    if (!ifs.is_open()) return;
    std::string line;
    while (std::getline(ifs, line)) {
      if (line.empty()) continue;
      std::stringstream ss(line);
      std::vector<std::string> cols;
      std::string col;
      while (std::getline(ss, col, '\t')) cols.push_back(col);
      if (cols.size() < 12) continue;
      try {
        LinuxTaskRecord r;
        r.task_id = cols[0];
        r.url = cols[1];
        r.save_directory = cols[2];
        r.file_name = cols[3];
        r.save_path = cols[4];
        r.status = cols[5];
        if (r.status == "running" || r.status == "queued") {
          r.status = auto_resume_ ? "queued" : "paused";
        }
        r.group = cols[6];
        r.priority = cols[7];
        r.downloaded_bytes = std::stoll(cols[8]);
        r.total_bytes = std::stoll(cols[9]);
        r.progress = (r.total_bytes > 0)
                         ? std::clamp(static_cast<double>(r.downloaded_bytes) /
                                          static_cast<double>(r.total_bytes),
                                      0.0, 1.0)
                         : 0.0;
        r.created_at_ms = std::stoll(cols[10]);
        r.updated_at_ms = std::stoll(cols[11]);
        if (r.status != "completed") {
          SyncDownloadedBytesFromDiskLocked(&r);
        }
        tasks_[r.task_id] = r;
      } catch (const std::exception&) {
        continue;
      }
    }
  }

  std::mutex mu_;
  XueHuaNaviteBackgroundDownloaderPlugin* plugin_ = nullptr;
  bool loaded_ = false;
  int max_concurrent_tasks_ = 3;
  int connect_timeout_ms_ = 15000;
  int read_timeout_ms_ = 30000;
  int64_t progress_interval_ms_ = 250;
  bool enable_notifications_ = true;
  std::string user_agent_ = "XueHuaNativeBackgroundDownloader/1.1.0";
  std::map<std::string, std::string> default_headers_;
  bool auto_resume_ = false;
  MultipartConfigRecord multipart_config_;
  int max_total_connections_ = 12;
  int64_t max_bytes_per_second_ = 0;
  int buffer_size_bytes_ = 64 * 1024;
  bool check_disk_space_ = true;
  int max_redirects_ = 10;

  ConnectionPermitPool connection_pool_{12};
  BandwidthLimiter global_bandwidth_limiter_{0};

  std::map<std::string, LinuxTaskRecord> tasks_;
  std::map<std::string, std::shared_ptr<WorkerStopControl>> active_stops_;
  std::vector<WorkerThreadEntry> worker_threads_;
  std::atomic<bool> shutting_down_{false};
};

}  // namespace

/**
 * @brief 构建 Linux 平台原生下载能力响应（含 v1.1.0 分片与限速能力） / Builds Linux native capabilities response.
 * @return 包含能力映射的 FlMethodResponse / FlMethodResponse with capabilities map.
 */
FlMethodResponse* get_capabilities_response() {
  g_autoptr(FlValue) map = fl_value_new_map();
  fl_value_set_string_take(map, "platform", fl_value_new_string("linux"));
  fl_value_set_string_take(map, "nativeEngine",
                           fl_value_new_string("libcurl + GLib"));
  fl_value_set_string_take(map, "supportsBackgroundExecution",
                           fl_value_new_bool(TRUE));
  fl_value_set_string_take(map, "supportsPauseResume",
                           fl_value_new_bool(TRUE));
  fl_value_set_string_take(map, "supportsSystemNotifications",
                           fl_value_new_bool(TRUE));
  fl_value_set_string_take(map, "supportsPersistence",
                           fl_value_new_bool(TRUE));
  fl_value_set_string_take(map, "supportsChecksumVerification",
                           fl_value_new_bool(TRUE));
  fl_value_set_string_take(map, "supportsNetworkConstraints",
                           fl_value_new_bool(TRUE));
  std::string def_dir = DefaultDownloadDir();
  fl_value_set_string_take(map, "defaultDownloadDirectory",
                           fl_value_new_string(def_dir.c_str()));
  std::string store = TaskStorePath();
  fl_value_set_string_take(map, "taskStorePath",
                           fl_value_new_string(store.c_str()));
  fl_value_set_string_take(map, "supportsMultipartDownload",
                           fl_value_new_bool(TRUE));
  fl_value_set_string_take(map, "maxThreadsPerTask", fl_value_new_int(16));
  fl_value_set_string_take(map, "supportsBandwidthThrottling",
                           fl_value_new_bool(TRUE));
  return FL_METHOD_RESPONSE(fl_method_success_response_new(map));
}

static void xue_hua_navite_background_downloader_plugin_handle_method_call(
    XueHuaNaviteBackgroundDownloaderPlugin* self, FlMethodCall* method_call) {
  const gchar* method = fl_method_call_get_name(method_call);
  FlValue* args = fl_method_call_get_args(method_call);
  g_autoptr(FlMethodResponse) response =
      LinuxDownloaderEngine::Instance().HandleCall(method, args);
  fl_method_call_respond(method_call, response, nullptr);
}

static void xue_hua_navite_background_downloader_plugin_dispose(
    GObject* object) {
  XueHuaNaviteBackgroundDownloaderPlugin* self =
      XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN(object);
  LinuxDownloaderEngine::Instance().DetachPlugin(self);
  g_clear_object(&self->method_channel);
  g_clear_object(&self->event_channel);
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
  self->event_listening = false;
}

static void method_call_cb(FlMethodChannel* channel, FlMethodCall* method_call,
                           gpointer user_data) {
  XueHuaNaviteBackgroundDownloaderPlugin* plugin =
      XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN(user_data);
  xue_hua_navite_background_downloader_plugin_handle_method_call(plugin,
                                                                 method_call);
}

static FlMethodErrorResponse* event_listen_cb(FlEventChannel* channel,
                                              FlValue* args,
                                              gpointer user_data) {
  XueHuaNaviteBackgroundDownloaderPlugin* plugin =
      XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLUGIN(user_data);
  plugin->event_listening = true;
  return nullptr;
}

static FlMethodErrorResponse* event_cancel_cb(FlEventChannel* channel,
                                              FlValue* args,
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
  plugin->method_channel = fl_method_channel_new(
      fl_plugin_registrar_get_messenger(registrar),
      "com.kurban.xue_hua_navite_background_downloader/methods",
      FL_METHOD_CODEC(codec));
  fl_method_channel_set_method_call_handler(
      plugin->method_channel, method_call_cb, g_object_ref(plugin),
      g_object_unref);

  plugin->event_channel = fl_event_channel_new(
      fl_plugin_registrar_get_messenger(registrar),
      "com.kurban.xue_hua_navite_background_downloader/events",
      FL_METHOD_CODEC(codec));
  fl_event_channel_set_stream_handlers(plugin->event_channel, event_listen_cb,
                                       event_cancel_cb, g_object_ref(plugin),
                                       g_object_unref);

  LinuxDownloaderEngine::Instance().AttachPlugin(plugin);
  g_object_unref(plugin);
}
