#include "engine/linux_downloader_engine.h"

#include <fcntl.h>
#include <flutter_linux/flutter_linux.h>
#include <gio/gio.h>
#include <glib.h>
#include <gtk/gtk.h>
#include <sys/stat.h>
#include <sys/wait.h>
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
#include <csignal>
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
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "concurrency/bandwidth_limiter.h"
#include "concurrency/connection_permit_pool.h"
#include "concurrency/scoped_worker_finish.h"
#include "concurrency/worker_stop_control.h"
#include "concurrency/worker_thread_entry.h"
#include "include/xue_hua_navite_background_downloader/xue_hua_navite_background_downloader_plugin.h"
#include "models/chunk_record.h"
#include "models/linux_task_record.h"
#include "models/multipart_config_record.h"
#include "models/sidecar_metadata.h"
#include "storage/download_file_helper.h"
#include "storage/task_persistence_store.h"
#include "transfer/chunk_curl_context.h"
#include "transfer/probe_header_context.h"
#include "transfer/single_curl_context.h"
#include "xue_hua_navite_background_downloader_plugin_private.h"

namespace xue_hua_linux_downloader {

namespace fs = std::filesystem;

namespace {

int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch())
      .count();
}

int64_t SafeFileSize(const fs::path& path) {
  std::error_code ec;
  const auto sz = fs::file_size(path, ec);
  if (ec) return 0;
  return static_cast<int64_t>(sz);
}

int PriorityLevel(const std::string& p) {
  if (p == "critical") return 3;
  if (p == "high") return 2;
  if (p == "normal") return 1;
  return 0;
}

std::string SanitizeFileName(const std::string& name) {
  return DownloadFileHelper::SanitizeFileName(name, NowMs());
}

std::string InferFileNameFromUrl(const std::string& url) {
  return DownloadFileHelper::InferFileNameFromUrl(url, NowMs());
}

fs::path ResolveDestinationPath(const fs::path& dir,
                                const std::string& file_name,
                                const std::string& conflict_resolution,
                                const std::set<std::string>& reserved_paths) {
  return DownloadFileHelper::ResolveDestinationPath(
      dir, file_name, conflict_resolution, reserved_paths, NowMs());
}

std::string ReplaceAll(std::string text, const std::string& from,
                       const std::string& to) {
  if (from.empty()) return text;
  size_t pos = 0;
  while ((pos = text.find(from, pos)) != std::string::npos) {
    text.replace(pos, from.size(), to);
    pos += to.size();
  }
  return text;
}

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

std::string DefaultDownloadDir() {
  const char* dl = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
  std::error_code tmp_ec;
  fs::path base = dl ? fs::path(dl) : fs::temp_directory_path(tmp_ec);
  if (tmp_ec || base.empty()) {
    base = fs::path("/tmp");
  }
  fs::path dir = base / "XueHuaDownloads";
  std::error_code ec;
  fs::create_directories(dir, ec);
  return dir.string();
}

std::string TaskStorePath() {
  return (fs::path(DefaultDownloadDir()) / "xue_hua_downloader_tasks.json")
      .string();
}

std::string LegacyTaskStorePath() {
  return (fs::path(DefaultDownloadDir()) / "xue_hua_downloader_tasks.tsv")
      .string();
}

bool HasEnoughDiskSpace(const std::string& dir_path, int64_t required_bytes) {
  if (required_bytes <= 0) return true;
  std::error_code ec;
  auto sp = fs::space(fs::path(dir_path), ec);
  if (ec) return true;
  return static_cast<int64_t>(sp.available) >= required_bytes;
}

std::string GetFlString(FlValue* map, const char* key,
                        const std::string& fallback = "") {
  if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return fallback;
  FlValue* v = fl_value_lookup_string(map, key);
  if (v && fl_value_get_type(v) == FL_VALUE_TYPE_STRING) {
    return fl_value_get_string(v);
  }
  return fallback;
}

bool GetFlBool(FlValue* map, const char* key, bool fallback = false) {
  if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return fallback;
  FlValue* v = fl_value_lookup_string(map, key);
  if (v && fl_value_get_type(v) == FL_VALUE_TYPE_BOOL) {
    return fl_value_get_bool(v);
  }
  return fallback;
}

int64_t GetFlInt(FlValue* map, const char* key, int64_t fallback = 0) {
  if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return fallback;
  FlValue* v = fl_value_lookup_string(map, key);
  if (v && fl_value_get_type(v) == FL_VALUE_TYPE_INT) {
    return fl_value_get_int(v);
  }
  return fallback;
}

bool HasFlInt(FlValue* map, const char* key) {
  if (!map || fl_value_get_type(map) != FL_VALUE_TYPE_MAP) return false;
  FlValue* v = fl_value_lookup_string(map, key);
  return v && fl_value_get_type(v) == FL_VALUE_TYPE_INT;
}

std::string AsciiLower(std::string value) {
  for (char& ch : value) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return value;
}

bool HasCrLf(const std::string& s) {
  return s.find('\r') != std::string::npos ||
         s.find('\n') != std::string::npos;
}

std::map<std::string, std::string> MergeSanitizedHeaders(
    const std::map<std::string, std::string>& base,
    const std::map<std::string, std::string>& extra) {
  std::map<std::string, std::string> merged;
  auto upsert = [&](const std::string& key, const std::string& val) {
    if (key.empty() || HasCrLf(key) || HasCrLf(val)) return;
    const std::string lower = AsciiLower(key);
    if (lower == "user-agent" || lower == "accept-encoding") return;
    for (auto it = merged.begin(); it != merged.end();) {
      if (AsciiLower(it->first) == lower) {
        it = merged.erase(it);
      } else {
        ++it;
      }
    }
    merged[key] = val;
  };
  for (const auto& kv : base) upsert(kv.first, kv.second);
  for (const auto& kv : extra) upsert(kv.first, kv.second);
  return merged;
}

std::string Trim(std::string s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
    s.erase(s.begin());
  }
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
    s.pop_back();
  }
  return s;
}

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

[[maybe_unused]] std::vector<ChunkRecord> PlanChunks(
    int64_t total_bytes, const MultipartConfigRecord& config) {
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

[[maybe_unused]] bool ParseContentRange(const std::string& header,
                                        int64_t* out_start,
                                        int64_t* out_end,
                                        int64_t* out_total) {
  std::string lower = AsciiLower(header);
  auto bpos = lower.find("bytes");
  if (bpos == std::string::npos) return false;
  size_t pos = bpos + 5;
  while (pos < lower.size() &&
         std::isspace(static_cast<unsigned char>(lower[pos]))) {
    ++pos;
  }
  auto dash = lower.find('-', pos);
  auto slash = lower.find('/', dash == std::string::npos ? pos : dash + 1);
  if (dash == std::string::npos || slash == std::string::npos) return false;
  int64_t start = -1;
  int64_t end = -1;
  int64_t total = -1;
  if (!DownloadFileHelper::TryParseInt64(lower.substr(pos, dash - pos),
                                         &start) ||
      !DownloadFileHelper::TryParseInt64(
          lower.substr(dash + 1, slash - dash - 1), &end)) {
    return false;
  }
  std::string tail = Trim(lower.substr(slash + 1));
  if (tail != "*" && !tail.empty()) {
    if (!DownloadFileHelper::TryParseInt64(tail, &total)) return false;
  }
  if (out_start) *out_start = start;
  if (out_end) *out_end = end;
  if (out_total) *out_total = total;
  return start >= 0 && end >= start;
}

[[maybe_unused]] int64_t ParseTotalFromContentRange(const std::string& header) {
  int64_t total = -1;
  if (ParseContentRange(header, nullptr, nullptr, &total) && total > 0) {
    return total;
  }
  auto slash = header.find_last_of('/');
  if (slash == std::string::npos || slash + 1 >= header.size()) return -1;
  std::string tail = Trim(header.substr(slash + 1));
  if (tail == "*" || tail.empty()) return -1;
  int64_t parsed = -1;
  return DownloadFileHelper::TryParseInt64(tail, &parsed) ? parsed : -1;
}

[[maybe_unused]] void WriteSidecarMetadata(const std::string& save_path,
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

void DeleteSidecarFiles(const std::string& save_path) {
  std::error_code ec;
  fs::remove(save_path + ".part.meta", ec);
  fs::remove(save_path + ".part.meta.tmp", ec);
}

[[maybe_unused]] bool PwriteAll(int fd, const char* data, size_t len,
                                int64_t offset) {
  size_t done = 0;
  while (done < len) {
    ssize_t n =
        ::pwrite(fd, data + done, len - done, static_cast<off_t>(offset + done));
    if (n < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    if (n == 0) return false;
    done += static_cast<size_t>(n);
  }
  return true;
}

[[maybe_unused]] void SleepInterruptibly(
    int64_t delay_ms,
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

}  // namespace

/**
 * @brief Linux 平台多线程分片下载核心引擎（基于 libcurl + POSIX pwrite + GLib）。
 *
 * Core multi-task parallel multipart download engine for Linux using libcurl, POSIX pwrite, and GLib.
 */
class LinuxDownloaderEngine {
 public:
  static LinuxDownloaderEngine& Instance() {
    static LinuxDownloaderEngine inst;
    return inst;
  }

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

  void AttachPlugin(XueHuaNaviteBackgroundDownloaderPlugin* plugin) {
    std::lock_guard<std::mutex> lock(mu_);
    plugin_ = plugin;
    if (!loaded_) {
      loaded_ = true;
      LoadPersistedLocked();
    }
  }

  void DetachPlugin(XueHuaNaviteBackgroundDownloaderPlugin* plugin) {
    std::lock_guard<std::mutex> lock(mu_);
    if (plugin_ == plugin) {
      plugin_ = nullptr;
    }
  }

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
                                  "XueHuaNativeBackgroundDownloader/1.2.0");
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
        if (!startup_interrupted_task_ids_.empty()) {
          std::set<std::string> interrupted =
              std::move(startup_interrupted_task_ids_);
          startup_interrupted_task_ids_.clear();
          if (auto_resume_) {
            bool resumed_any = false;
            const int64_t now = NowMs();
            for (const auto& id : interrupted) {
              auto it = tasks_.find(id);
              if (it != tasks_.end() && it->second.status == "paused") {
                it->second.status = "queued";
                it->second.updated_at_ms = now;
                EmitEventOnMain(it->second);
                resumed_any = true;
              }
            }
            if (resumed_any) {
              PersistLocked();
            }
          }
        }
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
        startup_interrupted_task_ids_.erase(kv.first);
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
      std::vector<const LinuxTaskRecord*> sorted;
      for (const auto& kv : tasks_) {
        if (!group.empty() && kv.second.group != group) continue;
        sorted.push_back(&kv.second);
      }
      std::sort(sorted.begin(), sorted.end(),
                [](const LinuxTaskRecord* a, const LinuxTaskRecord* b) {
                  return a->created_at_ms > b->created_at_ms;
                });
      g_autoptr(FlValue) list = fl_value_new_list();
      for (const LinuxTaskRecord* rec : sorted) {
        fl_value_append_take(list, rec->ToFlValue());
      }
      return FL_METHOD_RESPONSE(fl_method_success_response_new(list));
    }

    return FL_METHOD_RESPONSE(fl_method_not_implemented_response_new());
  }

  void UpdateProgressFromWorker(
      const std::string& task_id,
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
    r->downloaded_bytes = SafeFileSize(part);
    if (r->total_bytes > 0) {
      r->progress = std::clamp(static_cast<double>(r->downloaded_bytes) /
                                   static_cast<double>(r->total_bytes),
                               0.0, 1.0);
    }
  }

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
    startup_interrupted_task_ids_.erase(task_id);
    fs::path final_path = ResolveDestinationPath(
        dir_path, file_name, conflict, ReservedTaskPathsLocked(task_id));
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
      rec.notify_running_body = GetFlString(notify, "runningBody", "");
      rec.notify_completed_body = GetFlString(notify, "completedBody", "");
      rec.notify_failed_body = GetFlString(notify, "failedBody", "");
      rec.notify_show_progress = GetFlBool(notify, "showProgress", true);
    }
    rec.created_at_ms = NowMs();
    rec.updated_at_ms = rec.created_at_ms;

    tasks_[task_id] = rec;
    PersistLocked();
    EmitEventOnMain(rec);
    return rec;
  }

  LinuxTaskRecord* PauseLocked(const std::string& id) {
    startup_interrupted_task_ids_.erase(id);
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

  LinuxTaskRecord* ResumeLocked(const std::string& id) {
    startup_interrupted_task_ids_.erase(id);
    auto it = tasks_.find(id);
    if (it == tasks_.end()) return nullptr;
    auto& r = it->second;
    if (r.status != "paused" && r.status != "failed") return &r;
    SyncDownloadedBytesFromDiskLocked(&r);
    r.status = "queued";
    r.error_code.clear();
    r.error_message.clear();
    r.http_status_code = 0;
    r.error_recoverable = true;
    r.active_chunk_count = 0;
    r.updated_at_ms = NowMs();
    PersistLocked();
    EmitEventOnMain(r);
    return &r;
  }

  LinuxTaskRecord* CancelLocked(const std::string& id, bool del_partial) {
    startup_interrupted_task_ids_.erase(id);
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

  LinuxTaskRecord* RetryLocked(const std::string& id) {
    startup_interrupted_task_ids_.erase(id);
    auto it = tasks_.find(id);
    if (it == tasks_.end()) return nullptr;
    auto& r = it->second;
    if (r.status != "failed" && r.status != "canceled") return &r;

    std::error_code ec;
    if (r.conflict_resolution == "uniqueName" &&
        fs::exists(fs::path(r.save_path), ec)) {
      fs::path unique = ResolveDestinationPath(
          fs::path(r.save_directory), r.file_name, "uniqueName",
          ReservedTaskPathsLocked(id));
      r.file_name = unique.filename().string();
      r.save_path = unique.string();
    }

    fs::path part(r.save_path + ".part");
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
    r.computed_checksum.clear();
    r.completed_at_ms = 0;
    r.error_code.clear();
    r.error_message.clear();
    r.http_status_code = 0;
    r.error_recoverable = true;
    r.active_chunk_count = 0;
    r.updated_at_ms = NowMs();
    PersistLocked();
    EmitEventOnMain(r);
    return &r;
  }

  bool RemoveLocked(const std::string& id, bool del_file) {
    startup_interrupted_task_ids_.erase(id);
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

  void EraseActiveStopLocked(
      const std::string& task_id,
      const std::shared_ptr<WorkerStopControl>& stop_ctrl) {
    auto it = active_stops_.find(task_id);
    if (it != active_stops_.end() && it->second == stop_ctrl) {
      active_stops_.erase(it);
    }
  }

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

  void RunWorker(std::string task_id,
                 std::shared_ptr<WorkerStopControl> stop_ctrl,
                 std::shared_ptr<std::atomic<bool>> finished_flag) {
    std::atomic<bool>* stop_flag = &stop_ctrl->stopped;
    ScopedWorkerFinish scoped_finish{finished_flag};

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

    if (snap.requires_unmetered_network) {
      GNetworkMonitor* monitor = g_network_monitor_get_default();
      if (monitor && g_network_monitor_get_network_metered(monitor)) {
        fail_and_return("unmetered_network_required",
                        "Unmetered network is required", 0, true);
        return;
      }
    }

    if (fs::exists(dest_path, ec)) {
      if (snap.conflict_resolution == "skip") {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = tasks_.find(task_id);
        if (it != tasks_.end() && it->second.status == "running") {
          const int64_t size = SafeFileSize(dest_path);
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
      } else if (snap.conflict_resolution == "uniqueName") {
        std::lock_guard<std::mutex> lock(mu_);
        fs::path unique = ResolveDestinationPath(
            fs::path(snap.save_directory), snap.file_name, "uniqueName",
            ReservedTaskPathsLocked(task_id));
        snap.file_name = unique.filename().string();
        snap.save_path = unique.string();
        dest_path = unique;
        part_path = fs::path(snap.save_path + ".part");
        auto it = tasks_.find(task_id);
        if (it != tasks_.end()) {
          it->second.file_name = snap.file_name;
          it->second.save_path = snap.save_path;
          it->second.updated_at_ms = NowMs();
          PersistLocked();
        }
      }
    }

    if (check_disk && snap.has_expected_file_size &&
        snap.expected_file_size > 0) {
      int64_t existing = fs::exists(part_path, ec) ? SafeFileSize(part_path) : 0;
      int64_t required =
          std::max<int64_t>(0, snap.expected_file_size - existing);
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

    auto build_header_list =
        [&](const std::map<std::string, std::string>& extra) {
          curl_slist* list = nullptr;
          const auto merged = MergeSanitizedHeaders(snap.headers, extra);
          for (const auto& kv : merged) {
            std::string line = kv.first + ": " + kv.second;
            list = curl_slist_append(list, line.c_str());
          }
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
      if (!user_agent.empty() && !HasCrLf(user_agent)) {
        curl_easy_setopt(curl, CURLOPT_USERAGENT, user_agent.c_str());
      }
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
          fs::remove(part_path, ec);
          DeleteSidecarFiles(snap.save_path);
        } else if (snap.allow_pause && fs::exists(part_path, ec)) {
          offset = SafeFileSize(part_path);
        }

        CURL* curl = curl_easy_init();
        bool single_ok = false;
        bool retry_416 = false;
        if (curl) {
          std::ofstream ofs;
          std::map<std::string, std::string> extra;
          if (offset > 0) {
            const std::string validator =
                DownloadFileHelper::SelectIfRangeValidator(snap.etag,
                                                           snap.last_modified);
            if (!validator.empty()) extra["If-Range"] = validator;
          }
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

          SingleCurlContext sctx;
          sctx.engine = this;
          sctx.task_id = task_id;
          sctx.part_path = part_path;
          sctx.ofs = &ofs;
          sctx.initial_offset = offset;
          sctx.offset = offset;
          sctx.range_requested = (offset > 0);
          sctx.interval_ms = interval_ms;
          sctx.last_emit_ms = NowMs();
          sctx.last_bytes = offset;
          sctx.expected_etag = snap.etag;
          sctx.expected_last_modified = snap.last_modified;
          sctx.stop_flag = stop_flag;
          sctx.task_limiter = task_limiter.get();

          auto header_cb = +[](char* buffer, size_t size, size_t nitems,
                               void* userdata) -> size_t {
            auto* c = static_cast<SingleCurlContext*>(userdata);
            try {
              size_t total = size * nitems;
              std::string line(buffer, total);
              if (line.rfind("HTTP/", 0) == 0) {
                std::istringstream iss(line);
                std::string proto;
                int st = 0;
                iss >> proto >> st;
                c->status_code = st;
                c->header_ok = true;
                c->saw_valid_content_range = false;
                c->content_length = -1;
                c->expected_total = -1;
                c->etag.clear();
                c->last_modified.clear();
                c->content_type.clear();
                c->accept_ranges.clear();
              } else {
                auto colon = line.find(':');
                if (colon != std::string::npos) {
                  std::string key = AsciiLower(Trim(line.substr(0, colon)));
                  std::string val = Trim(line.substr(colon + 1));
                  if (key == "etag") {
                    c->etag = val;
                    if (c->range_requested && c->status_code == 206 &&
                        !c->expected_etag.empty() && !val.empty() &&
                        val != c->expected_etag) {
                      c->header_ok = false;
                    }
                  } else if (key == "last-modified") {
                    c->last_modified = val;
                    if (c->range_requested && c->status_code == 206 &&
                        c->expected_etag.empty() &&
                        !c->expected_last_modified.empty() && !val.empty() &&
                        val != c->expected_last_modified) {
                      c->header_ok = false;
                    }
                  } else if (key == "content-type") {
                    c->content_type = val;
                  } else if (key == "accept-ranges") {
                    c->accept_ranges = AsciiLower(val);
                  } else if (key == "content-length") {
                    int64_t cl = -1;
                    if (DownloadFileHelper::TryParseInt64(val, &cl) &&
                        cl >= 0) {
                      c->content_length = cl;
                      if (c->status_code == 200) {
                        c->expected_total = cl;
                      }
                    }
                  } else if (key == "content-range" && c->status_code == 206) {
                    int64_t cr_start = -1;
                    int64_t cr_end = -1;
                    int64_t cr_total = -1;
                    if (ParseContentRange(val, &cr_start, &cr_end, &cr_total) &&
                        cr_start == c->initial_offset) {
                      c->saw_valid_content_range = true;
                      if (cr_total > 0) {
                        c->expected_total = cr_total;
                      }
                    } else {
                      c->header_ok = false;
                    }
                  }
                }
              }
              return total;
            } catch (...) {
              c->header_ok = false;
              return 0;
            }
          };

          auto write_cb = +[](char* ptr, size_t size, size_t nmemb,
                              void* userdata) -> size_t {
            auto* c = static_cast<SingleCurlContext*>(userdata);
            try {
              if (c->stop_flag->load() || c->engine->shutting_down_.load()) {
                return 0;
              }
              if (c->status_code < 200 || c->status_code >= 300) {
                return size * nmemb;
              }
              if (!c->stream_opened) {
                if (c->range_requested && c->status_code == 206) {
                  if (!c->header_ok || !c->saw_valid_content_range) {
                    c->header_ok = false;
                    return 0;
                  }
                  c->ofs->open(c->part_path, std::ios::binary | std::ios::app);
                } else {
                  if (c->range_requested) {
                    c->server_restarted = true;
                    c->offset = 0;
                    c->last_bytes = 0;
                  }
                  c->ofs->open(c->part_path,
                               std::ios::binary | std::ios::trunc);
                }
                if (!c->ofs->is_open()) {
                  c->write_failed = true;
                  return 0;
                }
                c->stream_opened = true;
              }
              size_t total = size * nmemb;
              c->ofs->write(ptr, static_cast<std::streamsize>(total));
              if (!c->ofs->good()) {
                c->write_failed = true;
                return 0;
              }
              c->engine->global_bandwidth_limiter_.Consume(
                  static_cast<int64_t>(total), *c->stop_flag,
                  c->engine->shutting_down_);
              if (c->task_limiter) {
                c->task_limiter->Consume(static_cast<int64_t>(total),
                                         *c->stop_flag,
                                         c->engine->shutting_down_);
              }
              return total;
            } catch (...) {
              c->write_failed = true;
              return 0;
            }
          };

          auto xfer_cb = +[](void* clientp, curl_off_t dltotal, curl_off_t dlnow,
                             curl_off_t, curl_off_t) -> int {
            try {
              auto* c = static_cast<SingleCurlContext*>(clientp);
              if (c->stop_flag->load() || c->engine->shutting_down_.load()) {
                return 1;
              }
              int64_t now = NowMs();
              int64_t elapsed = now - c->last_emit_ms;
              if (elapsed >= c->interval_ms) {
                int64_t cur = c->offset + static_cast<int64_t>(dlnow);
                int64_t tot =
                    c->expected_total > 0
                        ? c->expected_total
                        : (dltotal > 0
                               ? (c->offset + static_cast<int64_t>(dltotal))
                               : -1);
                int64_t delta = std::max<int64_t>(0, cur - c->last_bytes);
                double inst =
                    elapsed > 0
                        ? (static_cast<double>(delta) * 1000.0 / elapsed)
                        : 0.0;
                c->smoothed_speed =
                    c->smoothed_speed <= 0.0
                        ? inst
                        : (c->smoothed_speed * 0.65 + inst * 0.35);
                int64_t rem =
                    (tot > cur && c->smoothed_speed > 1.0)
                        ? static_cast<int64_t>((tot - cur) * 1000.0 /
                                               c->smoothed_speed)
                        : -1;
                c->engine->UpdateProgressFromWorker(
                    c->task_id, cur, tot, c->smoothed_speed, rem, false, 1, 1);
                c->last_emit_ms = now;
                c->last_bytes = cur;
              }
              return 0;
            } catch (...) {
              return 1;
            }
          };

          curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header_cb);
          curl_easy_setopt(curl, CURLOPT_HEADERDATA, &sctx);
          curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
          curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sctx);
          curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
          curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xfer_cb);
          curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &sctx);

          CURLcode res = curl_easy_perform(curl);
          if (ofs.is_open()) {
            ofs.flush();
            if (!ofs.good()) sctx.write_failed = true;
            ofs.close();
          } else if (res == CURLE_OK && sctx.status_code >= 200 &&
                     sctx.status_code < 300 && !sctx.range_requested) {
            std::ofstream empty_ofs(part_path,
                                    std::ios::binary | std::ios::trunc);
            if (!empty_ofs.is_open()) {
              sctx.write_failed = true;
            }
          }
          long code = 0;
          curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
          http_code = static_cast<int>(code);

          if (http_code >= 200 && http_code < 300) {
            if (!sctx.etag.empty()) snap.etag = sctx.etag;
            if (!sctx.last_modified.empty()) {
              snap.last_modified = sctx.last_modified;
            }
            if (!sctx.content_type.empty()) snap.mime_type = sctx.content_type;
            const bool srv_resume =
                snap.allow_pause &&
                (http_code == 206 ||
                 sctx.accept_ranges.find("bytes") != std::string::npos);
            snap.supports_resume = srv_resume;
            std::lock_guard<std::mutex> lock(mu_);
            auto it = tasks_.find(task_id);
            if (it != tasks_.end()) {
              it->second.etag = snap.etag;
              it->second.last_modified = snap.last_modified;
              it->second.mime_type = snap.mime_type;
              it->second.supports_resume = srv_resume;
            }
          }

          if (sctx.write_failed) {
            err_code = "disk_error";
            err_msg = "Failed to write partial file";
            err_recoverable = false;
          } else if (http_code == 416 && offset > 0 && single_try == 0) {
            retry_416 = true;
          } else if (sctx.range_requested && http_code == 206 &&
                     !sctx.header_ok) {
            if (single_try == 0) {
              retry_416 = true;
            } else {
              err_code = "etag_mismatch";
              err_msg = "Invalid Content-Range response on resume";
              err_recoverable = false;
            }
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
          } else if (sctx.expected_total > 0 &&
                     SafeFileSize(part_path) < sctx.expected_total) {
            err_code = "network_error";
            err_msg = "Premature EOF before expected content length";
            err_recoverable = true;
          } else {
            single_ok = true;
          }
          curl_slist_free_all(hdrs);
          curl_easy_cleanup(curl);
        }
        connection_pool_.Release();
        if (retry_416) {
          fs::remove(part_path, ec);
          DeleteSidecarFiles(snap.save_path);
          snap.etag.clear();
          snap.last_modified.clear();
          continue;
        }
        return single_ok;
      }
      return false;
    };

    auto run_multipart_curl = [&](SidecarMetadata state,
                                  bool allow_reset,
                                  bool is_fresh_start) -> bool {
      if (is_fresh_start) {
        fs::remove(part_path, ec);
      }
      if (check_disk && state.total_bytes > 0) {
        int64_t existing =
            fs::exists(part_path, ec) ? SafeFileSize(part_path) : 0;
        int64_t required = std::max<int64_t>(0, state.total_bytes - existing);
        if (!HasEnoughDiskSpace(snap.save_directory, required)) {
          err_code = "insufficient_storage";
          err_msg = "Insufficient disk space";
          err_recoverable = false;
          return false;
        }
      }

      std::deque<int> pending;
      int64_t initial_dl = 0;
      for (auto& c : state.chunks) {
        initial_dl += c.downloaded_bytes;
        if (!c.IsCompleted()) {
          if (c.status == "running" || c.status == "failed" ||
              c.status == "paused") {
            c.status = "pending";
          }
          c.retry_count = 0;
          pending.push_back(c.index);
        }
      }
      // Write sidecar metadata BEFORE preallocating .part so crashes never leave
      // a preallocated .part without .part.meta.
      WriteSidecarMetadata(snap.save_path, state);

      int fd = ::open(part_path.c_str(), O_RDWR | O_CREAT, 0644);
      if (fd < 0) {
        err_code = "disk_error";
        err_msg = "Failed to open partial file";
        err_recoverable = false;
        return false;
      }
      if (state.total_bytes > 0) {
        struct stat st{};
        const bool need_resize =
            (::fstat(fd, &st) != 0) ||
            (effective_mp.preallocate_file
                 ? (st.st_size != state.total_bytes)
                 : (st.st_size > state.total_bytes));
        if (need_resize) {
          if (::ftruncate(fd, static_cast<off_t>(state.total_bytes)) != 0) {
            ::close(fd);
            err_code = "disk_error";
            err_msg = "Failed to resize partial file via ftruncate";
            err_recoverable = false;
            return false;
          }
        }
      }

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
              ChunkCurlContext cctx{this,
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
                      DownloadFileHelper::SelectIfRangeValidator(
                          state.etag, state.last_modified);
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
                  auto* c = static_cast<ChunkCurlContext*>(userdata);
                  try {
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
                        std::string key =
                            AsciiLower(Trim(line.substr(0, colon)));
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
                  } catch (...) {
                    c->header_ok = false;
                    c->abort_mp->store(true);
                    return 0;
                  }
                };

                auto write_cb = +[](char* ptr, size_t size, size_t nmemb,
                                    void* userdata) -> size_t {
                  auto* c = static_cast<ChunkCurlContext*>(userdata);
                  try {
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
                            elapsed > 0 ? (static_cast<double>(delta) * 1000.0 /
                                           elapsed)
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
                    if (do_meta &&
                        !c->stop_ctrl->delete_partial_on_exit.load()) {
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
                  } catch (...) {
                    c->write_failed = true;
                    return 0;
                  }
                };

                auto xfer_cb = +[](void* clientp, curl_off_t, curl_off_t,
                                   curl_off_t, curl_off_t) -> int {
                  try {
                    auto* c = static_cast<ChunkCurlContext*>(clientp);
                    return (c->stop_ctrl->stopped.load() ||
                            c->engine->shutting_down_.load() ||
                            c->abort_mp->load())
                               ? 1
                               : 0;
                  } catch (...) {
                    return 1;
                  }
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
                const int shift = std::min(chunk_attempt - 1, 6);
                const int64_t mult = 1LL << shift;
                const int64_t base = effective_mp.retry_base_delay_ms;
                const int64_t capped =
                    (base > effective_mp.retry_max_delay_ms / mult)
                        ? effective_mp.retry_max_delay_ms
                        : (base * mult);
                SleepInterruptibly(capped, *stop_flag, shutting_down_,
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
      for (const auto& c : state.chunks) {
        if (!c.IsCompleted()) {
          err_code = "network_error";
          err_msg = "Incomplete multipart chunks";
          err_recoverable = true;
          return false;
        }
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

      if (snap.requires_unmetered_network) {
        GNetworkMonitor* monitor = g_network_monitor_get_default();
        if (monitor && g_network_monitor_get_network_metered(monitor)) {
          err_code = "unmetered_network_required";
          err_msg = "Unmetered network is required";
          err_recoverable = true;
          ok = false;
          break;
        }
      }

      if (!can_multipart) {
        ok = run_single_stream_curl();
      } else {
        SidecarMetadata resumed;
        if (snap.allow_pause && fs::exists(part_path, ec) &&
            ReadSidecarMetadata(snap.save_path, &resumed) &&
            resumed.IsValidFor(snap.url)) {
          ok = run_multipart_curl(std::move(resumed), true, false);
        } else {
          bool use_mp = false;
          int64_t probed_total = -1;
          std::string probed_etag;
          std::string probed_lm;
          bool hard_fail = false;
          bool reused_200_completed = false;

          if (effective_mp.probe_strategy == "headFirst" ||
              effective_mp.probe_strategy == "headOnly") {
            CURLcode head_res = CURLE_FAILED_INIT;
            long head_code = 0;
            if (connection_pool_.Acquire(*stop_flag, shutting_down_)) {
              CURL* curl = curl_easy_init();
              if (curl) {
                curl_slist* hdrs = build_header_list({});
                apply_common_curl(curl, hdrs);
                curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
                ProbeHeaderContext pctx;
                auto hcb = +[](char* buf, size_t sz, size_t n,
                               void* ud) -> size_t {
                  try {
                    auto* p = static_cast<ProbeHeaderContext*>(ud);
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
                      if (k == "accept-ranges") {
                        p->accept_ranges = AsciiLower(v);
                      } else if (k == "etag") {
                        p->etag = v;
                      } else if (k == "last-modified") {
                        p->last_modified = v;
                      } else if (k == "content-length") {
                        int64_t cl = -1;
                        if (DownloadFileHelper::TryParseInt64(v, &cl)) {
                          p->content_length = cl;
                        }
                      }
                    }
                    return sz * n;
                  } catch (...) {
                    return 0;
                  }
                };
                curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, hcb);
                curl_easy_setopt(curl, CURLOPT_HEADERDATA, &pctx);
                head_res = curl_easy_perform(curl);
                curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &head_code);
                if (head_res == CURLE_OK && head_code >= 200 &&
                    head_code < 300 &&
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
              if (head_res != CURLE_OK) {
                err_code = "network_error";
                err_msg = curl_easy_strerror(head_res);
                err_recoverable = true;
              } else if (head_code >= 400) {
                http_code = static_cast<int>(head_code);
                err_code = "http_error";
                err_msg = "HTTP status " + std::to_string(http_code);
                err_recoverable =
                    (http_code == 408 || http_code == 429 ||
                     (http_code >= 500 && http_code <= 599));
              } else {
                err_code = "multipart_not_supported";
                err_msg = "Server HEAD probe does not support multipart ranges";
                err_recoverable = false;
              }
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
                ProbeHeaderContext pctx;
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

                auto hcb = +[](char* buf, size_t sz, size_t n,
                               void* ud) -> size_t {
                  try {
                    auto* p = static_cast<ProbeHeaderContext*>(ud);
                    std::string line(buf, sz * n);
                    if (line.rfind("HTTP/", 0) == 0) {
                      std::istringstream iss(line);
                      std::string proto;
                      iss >> proto >> p->status_code;
                      p->content_range.clear();
                      p->etag.clear();
                      p->last_modified.clear();
                      p->content_type.clear();
                      p->content_length = -1;
                    } else {
                      auto colon = line.find(':');
                      if (colon != std::string::npos) {
                        std::string k = AsciiLower(Trim(line.substr(0, colon)));
                        std::string v = Trim(line.substr(colon + 1));
                        if (k == "content-range") {
                          p->content_range = v;
                        } else if (k == "etag") {
                          p->etag = v;
                        } else if (k == "last-modified") {
                          p->last_modified = v;
                        } else if (k == "content-type") {
                          p->content_type = v;
                        } else if (k == "content-length") {
                          int64_t cl = -1;
                          if (DownloadFileHelper::TryParseInt64(v, &cl)) {
                            p->content_length = cl;
                          }
                        }
                      }
                    }
                    return sz * n;
                  } catch (...) {
                    return 0;
                  }
                };
                auto wcb = +[](char* ptr, size_t sz, size_t n,
                               void* ud) -> size_t {
                  auto* p = static_cast<ProbeHeaderContext*>(ud);
                  try {
                    if ((p->stop_flag && p->stop_flag->load()) ||
                        (p->engine && p->engine->shutting_down_.load())) {
                      return 0;
                    }
                    if (p->status_code == 200) {
                      if (!p->fallback_allowed) return 0;
                      if (!p->reuse_200) {
                        if (p->check_disk && p->content_length > 0 &&
                            !HasEnoughDiskSpace(p->save_dir,
                                                p->content_length)) {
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
                        double inst =
                            elapsed > 0 ? (static_cast<double>(delta) * 1000.0 /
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
                  } catch (...) {
                    p->write_error = true;
                    return 0;
                  }
                };

                curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, hcb);
                curl_easy_setopt(curl, CURLOPT_HEADERDATA, &pctx);
                curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, wcb);
                curl_easy_setopt(curl, CURLOPT_WRITEDATA, &pctx);

                CURLcode res = curl_easy_perform(curl);
                if (reuse_ofs.is_open()) {
                  reuse_ofs.flush();
                  if (!reuse_ofs.good()) pctx.write_error = true;
                  reuse_ofs.close();
                }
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
                    if (pctx.content_length > 0 &&
                        pctx.downloaded < pctx.content_length) {
                      hard_fail = true;
                      err_code = "network_error";
                      err_msg = "Premature EOF on reused 200 stream";
                      err_recoverable = true;
                    } else {
                      reused_200_completed = true;
                    }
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
              ok = run_multipart_curl(std::move(state), true, true);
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
      const int shift = std::min(attempt, 6);
      const int64_t mult = 1LL << shift;
      const int64_t delay_ms =
          (task_retry_base > effective_mp.retry_max_delay_ms / mult)
              ? effective_mp.retry_max_delay_ms
              : (task_retry_base * mult);
      SleepInterruptibly(delay_ms, *stop_flag, shutting_down_);
    }
#else
    (void)interval_ms;
    (void)effective_mp;
    (void)task_limiter;
    int64_t offset =
        (snap.allow_pause && fs::exists(part_path, ec)) ? SafeFileSize(part_path)
                                                        : 0;
    std::vector<std::string> args_storage;
    args_storage.push_back("curl");
    args_storage.push_back("-fsS");
    if (max_redirects > 0) {
      args_storage.push_back("-L");
      args_storage.push_back("--max-redirs");
      args_storage.push_back(std::to_string(max_redirects));
    }
    args_storage.push_back("--connect-timeout");
    args_storage.push_back(std::to_string(std::max(1, connect_ms / 1000)));
    args_storage.push_back("--speed-limit");
    args_storage.push_back("1");
    args_storage.push_back("--speed-time");
    args_storage.push_back(std::to_string(std::max(1, read_ms / 1000)));
    if (!user_agent.empty() && !HasCrLf(user_agent)) {
      args_storage.push_back("--user-agent");
      args_storage.push_back(user_agent);
    }
    for (const auto& kv : MergeSanitizedHeaders(snap.headers, {})) {
      args_storage.push_back("-H");
      args_storage.push_back(kv.first + ": " + kv.second);
    }
    if (!snap.method.empty() && snap.method != "GET" && snap.method != "get") {
      args_storage.push_back("-X");
      args_storage.push_back(snap.method);
    }
    if (!snap.post_body.empty()) {
      args_storage.push_back("--data-binary");
      args_storage.push_back(snap.post_body);
    }
    if (offset > 0) {
      args_storage.push_back("-C");
      args_storage.push_back(std::to_string(offset));
    }
    args_storage.push_back("-o");
    args_storage.push_back(part_path.string());
    args_storage.push_back("--");
    args_storage.push_back(snap.url);

    std::vector<gchar*> argv;
    argv.reserve(args_storage.size() + 1);
    for (auto& s : args_storage) {
      argv.push_back(const_cast<gchar*>(s.c_str()));
    }
    argv.push_back(nullptr);

    GPid child_pid = 0;
    GSpawnFlags flags = static_cast<GSpawnFlags>(
        G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD);
    gboolean spawned = g_spawn_async(nullptr, argv.data(), nullptr, flags,
                                     nullptr, nullptr, &child_pid, nullptr);
    if (spawned == TRUE && child_pid > 0) {
      int wait_status = 0;
      bool exited = false;
      while (!exited) {
        pid_t r = ::waitpid(child_pid, &wait_status, WNOHANG);
        if (r == child_pid) {
          exited = true;
          break;
        }
        if (r < 0) {
          if (errno == EINTR) continue;
          break;
        }
        if (stop_flag->load() || shutting_down_.load()) {
          ::kill(child_pid, SIGTERM);
          for (int i = 0; i < 10; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (::waitpid(child_pid, &wait_status, WNOHANG) == child_pid) {
              exited = true;
              break;
            }
          }
          if (!exited) {
            ::kill(child_pid, SIGKILL);
            ::waitpid(child_pid, &wait_status, 0);
          }
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
      g_spawn_close_pid(child_pid);
      ok = exited && WIFEXITED(wait_status) && (WEXITSTATUS(wait_status) == 0);
      if (!ok) err_msg = "curl transfer failed";
    } else {
      ok = false;
      err_msg = "Failed to spawn curl";
    }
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
          fs::exists(part_path, ec) ? SafeFileSize(part_path) : 0;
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
          fs::exists(dest_path, ec) ? SafeFileSize(dest_path) : 0;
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

  void SendDesktopNotificationLocked(const LinuxTaskRecord& rec) {
    if (!enable_notifications_ || !rec.notify_enabled) return;
    std::string title =
        rec.notify_title.empty() ? rec.file_name : rec.notify_title;
    std::string body;
    if (rec.status == "completed") {
      body = rec.notify_completed_body.empty()
                 ? ("Download complete: " + rec.file_name)
                 : ReplaceAll(rec.notify_completed_body, "{fileName}",
                              rec.file_name);
    } else {
      body = rec.notify_failed_body.empty()
                 ? ("Download failed: " + rec.file_name)
                 : ReplaceAll(rec.notify_failed_body, "{fileName}",
                              rec.file_name);
    }
    gchar* notify_bin = g_find_program_in_path("notify-send");
    if (notify_bin) {
      gchar* argv[] = {notify_bin, const_cast<char*>(title.c_str()),
                       const_cast<char*>(body.c_str()), nullptr};
      g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr,
                    nullptr, nullptr, nullptr);
      g_free(notify_bin);
    }
  }

  void EmitEventOnMain(const LinuxTaskRecord& rec) {
    FlValue* val = rec.ToFlValue();
    g_idle_add_full(
        G_PRIORITY_DEFAULT_IDLE,
        +[](gpointer data) -> gboolean {
          FlValue* v = static_cast<FlValue*>(data);
          LinuxDownloaderEngine::Instance().SendEventValue(v);
          return G_SOURCE_REMOVE;
        },
        val, reinterpret_cast<GDestroyNotify>(fl_value_unref));
  }

  void SendEventValue(FlValue* v) {
    std::lock_guard<std::mutex> lock(mu_);
    if (plugin_) {
      xue_hua_plugin_emit_event(plugin_, v);
    }
  }

  void PersistLocked() {
    TaskPersistenceStore::SaveTasks(fs::path(TaskStorePath()), tasks_);
  }

  void LoadPersistedLocked() {
    std::map<std::string, LinuxTaskRecord> loaded_tasks;
    bool migrated = false;
    if (!TaskPersistenceStore::LoadTasks(fs::path(TaskStorePath()),
                                         fs::path(LegacyTaskStorePath()),
                                         &loaded_tasks, &migrated)) {
      return;
    }
    for (auto& kv : loaded_tasks) {
      LinuxTaskRecord& r = kv.second;
      if (r.status == "running" || r.status == "queued") {
        if (auto_resume_) {
          r.status = "queued";
        } else {
          r.status = "paused";
          startup_interrupted_task_ids_.insert(r.task_id);
        }
      }
      if (r.status != "completed") {
        SyncDownloadedBytesFromDiskLocked(&r);
      }
      tasks_[r.task_id] = std::move(r);
    }
    if (migrated) {
      PersistLocked();
    }
  }

  std::set<std::string> ReservedTaskPathsLocked(
      const std::string& exclude_id) const {
    std::set<std::string> reserved;
    for (const auto& kv : tasks_) {
      if (kv.first == exclude_id) continue;
      const std::string& st = kv.second.status;
      if (st == "completed" || st == "canceled" || st == "failed") continue;
      reserved.insert(
          DownloadFileHelper::NormalizePathKey(fs::path(kv.second.save_path)));
    }
    return reserved;
  }

  std::mutex mu_;
  XueHuaNaviteBackgroundDownloaderPlugin* plugin_ = nullptr;
  bool loaded_ = false;
  int max_concurrent_tasks_ = 3;
  int connect_timeout_ms_ = 15000;
  int read_timeout_ms_ = 30000;
  int64_t progress_interval_ms_ = 250;
  bool enable_notifications_ = true;
  std::string user_agent_ = "XueHuaNativeBackgroundDownloader/1.2.0";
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
  std::set<std::string> startup_interrupted_task_ids_;
  std::map<std::string, std::shared_ptr<WorkerStopControl>> active_stops_;
  std::vector<WorkerThreadEntry> worker_threads_;
  std::atomic<bool> shutting_down_{false};
};

}  // namespace xue_hua_linux_downloader

FlMethodResponse* get_capabilities_response() {
  g_autoptr(FlValue) map = fl_value_new_map();
  fl_value_set_string_take(map, "platform", fl_value_new_string("linux"));
#if defined(HAVE_LIBCURL)
  fl_value_set_string_take(map, "nativeEngine",
                           fl_value_new_string("libcurl + GLib"));
#else
  fl_value_set_string_take(map, "nativeEngine",
                           fl_value_new_string("curl CLI + GLib"));
#endif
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
  std::string def_dir = xue_hua_linux_downloader::DefaultDownloadDir();
  fl_value_set_string_take(map, "defaultDownloadDirectory",
                           fl_value_new_string(def_dir.c_str()));
  std::string store = xue_hua_linux_downloader::TaskStorePath();
  fl_value_set_string_take(map, "taskStorePath",
                           fl_value_new_string(store.c_str()));
#if defined(HAVE_LIBCURL)
  fl_value_set_string_take(map, "supportsMultipartDownload",
                           fl_value_new_bool(TRUE));
  fl_value_set_string_take(map, "maxThreadsPerTask", fl_value_new_int(16));
  fl_value_set_string_take(map, "supportsBandwidthThrottling",
                           fl_value_new_bool(TRUE));
#else
  fl_value_set_string_take(map, "supportsMultipartDownload",
                           fl_value_new_bool(FALSE));
  fl_value_set_string_take(map, "maxThreadsPerTask", fl_value_new_int(1));
  fl_value_set_string_take(map, "supportsBandwidthThrottling",
                           fl_value_new_bool(FALSE));
#endif
  return FL_METHOD_RESPONSE(fl_method_success_response_new(map));
}

void xue_hua_engine_attach_plugin(
    XueHuaNaviteBackgroundDownloaderPlugin* plugin) {
  xue_hua_linux_downloader::LinuxDownloaderEngine::Instance().AttachPlugin(
      plugin);
}

void xue_hua_engine_detach_plugin(
    XueHuaNaviteBackgroundDownloaderPlugin* plugin) {
  xue_hua_linux_downloader::LinuxDownloaderEngine::Instance().DetachPlugin(
      plugin);
}

FlMethodResponse* xue_hua_engine_handle_call(const gchar* method,
                                             FlValue* args) {
  return xue_hua_linux_downloader::LinuxDownloaderEngine::Instance().HandleCall(
      method, args);
}
