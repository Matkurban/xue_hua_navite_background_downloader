#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "storage/task_persistence_store.h"

#include <windows.h>

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "storage/download_file_helper.h"

namespace fs = std::filesystem;

namespace xue_hua_navite_background_downloader {

namespace {

std::string JsonEscape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  return out;
}

void WriteStringMap(std::ostream& os,
                    const std::map<std::string, std::string>& m) {
  os << "{";
  bool first = true;
  for (const auto& kv : m) {
    if (!first) os << ",";
    first = false;
    os << "\"" << JsonEscape(kv.first) << "\":\"" << JsonEscape(kv.second)
       << "\"";
  }
  os << "}";
}

void SkipWs(const std::string& src, size_t& pos) {
  while (pos < src.size() &&
         std::isspace(static_cast<unsigned char>(src[pos]))) {
    ++pos;
  }
}

bool ConsumeChar(const std::string& src, size_t& pos, char expected) {
  SkipWs(src, pos);
  if (pos < src.size() && src[pos] == expected) {
    ++pos;
    return true;
  }
  return false;
}

void AppendUtf8CodePoint(std::string& out, uint32_t cp) {
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0x10FFFF) {
    out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

bool ParseHex4(const std::string& src, size_t& pos, uint32_t* out) {
  if (pos + 4 > src.size()) return false;
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) {
    char c = src[pos + i];
    v <<= 4;
    if (c >= '0' && c <= '9') {
      v |= static_cast<uint32_t>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      v |= static_cast<uint32_t>(10 + c - 'a');
    } else if (c >= 'A' && c <= 'F') {
      v |= static_cast<uint32_t>(10 + c - 'A');
    } else {
      return false;
    }
  }
  pos += 4;
  *out = v;
  return true;
}

bool ParseJsonString(const std::string& src, size_t& pos, std::string* out) {
  SkipWs(src, pos);
  if (pos >= src.size() || src[pos] != '"') return false;
  ++pos;
  std::string result;
  while (pos < src.size()) {
    char c = src[pos++];
    if (c == '"') {
      if (out) *out = std::move(result);
      return true;
    }
    if (c == '\\') {
      if (pos >= src.size()) return false;
      char esc = src[pos++];
      switch (esc) {
        case '"':
          result.push_back('"');
          break;
        case '\\':
          result.push_back('\\');
          break;
        case '/':
          result.push_back('/');
          break;
        case 'b':
          result.push_back('\b');
          break;
        case 'f':
          result.push_back('\f');
          break;
        case 'n':
          result.push_back('\n');
          break;
        case 'r':
          result.push_back('\r');
          break;
        case 't':
          result.push_back('\t');
          break;
        case 'u': {
          uint32_t cp = 0;
          if (!ParseHex4(src, pos, &cp)) return false;
          if (cp >= 0xD800 && cp <= 0xDBFF && pos + 2 <= src.size() &&
              src[pos] == '\\' && src[pos + 1] == 'u') {
            size_t saved = pos;
            pos += 2;
            uint32_t low = 0;
            if (ParseHex4(src, pos, &low) && low >= 0xDC00 && low <= 0xDFFF) {
              cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
            } else {
              pos = saved;
            }
          }
          AppendUtf8CodePoint(result, cp);
          break;
        }
        default:
          return false;
      }
    } else {
      result.push_back(c);
    }
  }
  return false;
}

bool ParseJsonBool(const std::string& src, size_t& pos, bool* out) {
  SkipWs(src, pos);
  if (src.compare(pos, 4, "true") == 0) {
    pos += 4;
    if (out) *out = true;
    return true;
  }
  if (src.compare(pos, 5, "false") == 0) {
    pos += 5;
    if (out) *out = false;
    return true;
  }
  return false;
}

bool ParseJsonInt64(const std::string& src, size_t& pos, int64_t* out) {
  SkipWs(src, pos);
  size_t start = pos;
  if (pos < src.size() && (src[pos] == '-' || src[pos] == '+')) ++pos;
  while (pos < src.size() &&
         std::isdigit(static_cast<unsigned char>(src[pos]))) {
    ++pos;
  }
  if (pos == start) return false;
  return DownloadFileHelper::TryParseInt64(src.substr(start, pos - start), out);
}

bool SkipJsonValue(const std::string& src, size_t& pos);

bool SkipJsonObject(const std::string& src, size_t& pos) {
  if (!ConsumeChar(src, pos, '{')) return false;
  SkipWs(src, pos);
  if (pos < src.size() && src[pos] == '}') {
    ++pos;
    return true;
  }
  while (pos < src.size()) {
    std::string k;
    if (!ParseJsonString(src, pos, &k)) return false;
    if (!ConsumeChar(src, pos, ':')) return false;
    if (!SkipJsonValue(src, pos)) return false;
    SkipWs(src, pos);
    if (pos < src.size() && src[pos] == ',') {
      ++pos;
      continue;
    }
    return ConsumeChar(src, pos, '}');
  }
  return false;
}

bool SkipJsonArray(const std::string& src, size_t& pos) {
  if (!ConsumeChar(src, pos, '[')) return false;
  SkipWs(src, pos);
  if (pos < src.size() && src[pos] == ']') {
    ++pos;
    return true;
  }
  while (pos < src.size()) {
    if (!SkipJsonValue(src, pos)) return false;
    SkipWs(src, pos);
    if (pos < src.size() && src[pos] == ',') {
      ++pos;
      continue;
    }
    return ConsumeChar(src, pos, ']');
  }
  return false;
}

bool SkipJsonValue(const std::string& src, size_t& pos) {
  SkipWs(src, pos);
  if (pos >= src.size()) return false;
  char c = src[pos];
  if (c == '"') return ParseJsonString(src, pos, nullptr);
  if (c == '{') return SkipJsonObject(src, pos);
  if (c == '[') return SkipJsonArray(src, pos);
  if (src.compare(pos, 4, "true") == 0) {
    pos += 4;
    return true;
  }
  if (src.compare(pos, 5, "false") == 0) {
    pos += 5;
    return true;
  }
  if (src.compare(pos, 4, "null") == 0) {
    pos += 4;
    return true;
  }
  size_t start = pos;
  while (pos < src.size() &&
         (std::isdigit(static_cast<unsigned char>(src[pos])) ||
          src[pos] == '-' || src[pos] == '+' || src[pos] == '.' ||
          src[pos] == 'e' || src[pos] == 'E')) {
    ++pos;
  }
  return pos > start;
}

bool ParseStringMap(const std::string& src,
                    size_t& pos,
                    std::map<std::string, std::string>* out) {
  if (!ConsumeChar(src, pos, '{')) return false;
  out->clear();
  SkipWs(src, pos);
  if (pos < src.size() && src[pos] == '}') {
    ++pos;
    return true;
  }
  while (pos < src.size()) {
    std::string k;
    std::string v;
    if (!ParseJsonString(src, pos, &k)) return false;
    if (!ConsumeChar(src, pos, ':')) return false;
    if (!ParseJsonString(src, pos, &v)) return false;
    (*out)[k] = v;
    SkipWs(src, pos);
    if (pos < src.size() && src[pos] == ',') {
      ++pos;
      continue;
    }
    return ConsumeChar(src, pos, '}');
  }
  return false;
}

bool ParseNotificationConfig(const std::string& src,
                             size_t& pos,
                             NotificationConfigRecord* out) {
  if (!ConsumeChar(src, pos, '{')) return false;
  NotificationConfigRecord cfg;
  SkipWs(src, pos);
  if (pos < src.size() && src[pos] == '}') {
    ++pos;
    *out = cfg;
    return true;
  }
  while (pos < src.size()) {
    std::string k;
    if (!ParseJsonString(src, pos, &k)) return false;
    if (!ConsumeChar(src, pos, ':')) return false;
    if (k == "enabled") {
      if (!ParseJsonBool(src, pos, &cfg.enabled)) return false;
    } else if (k == "title") {
      if (!ParseJsonString(src, pos, &cfg.title)) return false;
    } else if (k == "runningBody") {
      if (!ParseJsonString(src, pos, &cfg.running_body)) return false;
    } else if (k == "completedBody") {
      if (!ParseJsonString(src, pos, &cfg.completed_body)) return false;
    } else if (k == "failedBody") {
      if (!ParseJsonString(src, pos, &cfg.failed_body)) return false;
    } else if (k == "showProgress") {
      if (!ParseJsonBool(src, pos, &cfg.show_progress)) return false;
    } else {
      if (!SkipJsonValue(src, pos)) return false;
    }
    SkipWs(src, pos);
    if (pos < src.size() && src[pos] == ',') {
      ++pos;
      continue;
    }
    if (!ConsumeChar(src, pos, '}')) return false;
    *out = std::move(cfg);
    return true;
  }
  return false;
}

bool ParseMultipartConfig(const std::string& src,
                          size_t& pos,
                          MultipartConfigRecord* out) {
  if (!ConsumeChar(src, pos, '{')) return false;
  MultipartConfigRecord cfg;
  SkipWs(src, pos);
  if (pos < src.size() && src[pos] == '}') {
    ++pos;
    *out = cfg;
    return true;
  }
  while (pos < src.size()) {
    std::string k;
    if (!ParseJsonString(src, pos, &k)) return false;
    if (!ConsumeChar(src, pos, ':')) return false;
    int64_t iv = 0;
    if (k == "enabled") {
      if (!ParseJsonBool(src, pos, &cfg.enabled)) return false;
    } else if (k == "threadsPerTask") {
      if (!ParseJsonInt64(src, pos, &iv)) return false;
      cfg.threads_per_task = static_cast<int>(iv);
    } else if (k == "minFileSizeBytes") {
      if (!ParseJsonInt64(src, pos, &cfg.min_file_size_bytes)) return false;
    } else if (k == "minChunkSizeBytes") {
      if (!ParseJsonInt64(src, pos, &cfg.min_chunk_size_bytes)) return false;
    } else if (k == "maxChunkSizeBytes") {
      if (!ParseJsonInt64(src, pos, &cfg.max_chunk_size_bytes)) return false;
    } else if (k == "probeStrategy") {
      if (!ParseJsonString(src, pos, &cfg.probe_strategy)) return false;
    } else if (k == "chunkMaxRetries") {
      if (!ParseJsonInt64(src, pos, &iv)) return false;
      cfg.chunk_max_retries = static_cast<int>(iv);
    } else if (k == "retryBaseDelayMs") {
      if (!ParseJsonInt64(src, pos, &cfg.retry_base_delay_ms)) return false;
    } else if (k == "retryMaxDelayMs") {
      if (!ParseJsonInt64(src, pos, &cfg.retry_max_delay_ms)) return false;
    } else if (k == "fallbackToSingleStream") {
      if (!ParseJsonBool(src, pos, &cfg.fallback_to_single_stream))
        return false;
    } else if (k == "validateRangeConsistency") {
      if (!ParseJsonBool(src, pos, &cfg.validate_range_consistency))
        return false;
    } else if (k == "preallocateFile") {
      if (!ParseJsonBool(src, pos, &cfg.preallocate_file)) return false;
    } else {
      if (!SkipJsonValue(src, pos)) return false;
    }
    SkipWs(src, pos);
    if (pos < src.size() && src[pos] == ',') {
      ++pos;
      continue;
    }
    if (!ConsumeChar(src, pos, '}')) return false;
    *out = std::move(cfg);
    return true;
  }
  return false;
}

bool ParseErrorRecord(const std::string& src, size_t& pos, ErrorRecord* out) {
  if (!ConsumeChar(src, pos, '{')) return false;
  ErrorRecord err;
  SkipWs(src, pos);
  if (pos < src.size() && src[pos] == '}') {
    ++pos;
    *out = err;
    return true;
  }
  while (pos < src.size()) {
    std::string k;
    if (!ParseJsonString(src, pos, &k)) return false;
    if (!ConsumeChar(src, pos, ':')) return false;
    int64_t iv = 0;
    if (k == "hasError") {
      if (!ParseJsonBool(src, pos, &err.has_error)) return false;
    } else if (k == "code") {
      if (!ParseJsonString(src, pos, &err.code)) return false;
    } else if (k == "message") {
      if (!ParseJsonString(src, pos, &err.message)) return false;
    } else if (k == "httpStatusCode") {
      if (!ParseJsonInt64(src, pos, &iv)) return false;
      err.http_status_code = static_cast<int>(iv);
    } else if (k == "hasHttpStatus") {
      if (!ParseJsonBool(src, pos, &err.has_http_status)) return false;
    } else if (k == "isRecoverable") {
      if (!ParseJsonBool(src, pos, &err.is_recoverable)) return false;
    } else {
      if (!SkipJsonValue(src, pos)) return false;
    }
    SkipWs(src, pos);
    if (pos < src.size() && src[pos] == ',') {
      ++pos;
      continue;
    }
    if (!ConsumeChar(src, pos, '}')) return false;
    *out = std::move(err);
    return true;
  }
  return false;
}

bool ParseTaskObject(const std::string& src, size_t& pos, TaskRecord* out) {
  if (!ConsumeChar(src, pos, '{')) return false;
  TaskRecord r;
  SkipWs(src, pos);
  if (pos < src.size() && src[pos] == '}') {
    ++pos;
    *out = r;
    return true;
  }
  while (pos < src.size()) {
    std::string k;
    if (!ParseJsonString(src, pos, &k)) return false;
    if (!ConsumeChar(src, pos, ':')) return false;
    int64_t iv = 0;
    if (k == "taskId") {
      if (!ParseJsonString(src, pos, &r.task_id)) return false;
    } else if (k == "url") {
      if (!ParseJsonString(src, pos, &r.url)) return false;
    } else if (k == "method") {
      if (!ParseJsonString(src, pos, &r.method)) return false;
    } else if (k == "postBody") {
      if (!ParseJsonString(src, pos, &r.post_body)) return false;
    } else if (k == "saveDirectory") {
      if (!ParseJsonString(src, pos, &r.save_directory)) return false;
    } else if (k == "fileName") {
      if (!ParseJsonString(src, pos, &r.file_name)) return false;
    } else if (k == "savePath") {
      if (!ParseJsonString(src, pos, &r.save_path)) return false;
    } else if (k == "status") {
      if (!ParseJsonString(src, pos, &r.status)) return false;
    } else if (k == "group") {
      if (!ParseJsonString(src, pos, &r.group)) return false;
    } else if (k == "priority") {
      if (!ParseJsonString(src, pos, &r.priority)) return false;
    } else if (k == "conflictResolution") {
      if (!ParseJsonString(src, pos, &r.conflict_resolution)) return false;
    } else if (k == "downloadedBytes") {
      if (!ParseJsonInt64(src, pos, &r.downloaded_bytes)) return false;
    } else if (k == "totalBytes") {
      if (!ParseJsonInt64(src, pos, &r.total_bytes)) return false;
    } else if (k == "retryCount") {
      if (!ParseJsonInt64(src, pos, &iv)) return false;
      r.retry_count = static_cast<int>(iv);
    } else if (k == "maxRetries") {
      if (!ParseJsonInt64(src, pos, &iv)) return false;
      r.max_retries = static_cast<int>(iv);
    } else if (k == "supportsResume") {
      if (!ParseJsonBool(src, pos, &r.supports_resume)) return false;
    } else if (k == "allowPause") {
      if (!ParseJsonBool(src, pos, &r.allow_pause)) return false;
    } else if (k == "requiresUnmeteredNetwork") {
      if (!ParseJsonBool(src, pos, &r.requires_unmetered_network)) return false;
    } else if (k == "expectedChecksum") {
      if (!ParseJsonString(src, pos, &r.expected_checksum)) return false;
    } else if (k == "checksumAlgorithm") {
      if (!ParseJsonString(src, pos, &r.checksum_algorithm)) return false;
    } else if (k == "computedChecksum") {
      if (!ParseJsonString(src, pos, &r.computed_checksum)) return false;
    } else if (k == "mimeType") {
      if (!ParseJsonString(src, pos, &r.mime_type)) return false;
    } else if (k == "etag") {
      if (!ParseJsonString(src, pos, &r.etag)) return false;
    } else if (k == "lastModified") {
      if (!ParseJsonString(src, pos, &r.last_modified)) return false;
    } else if (k == "createdAtMs") {
      if (!ParseJsonInt64(src, pos, &r.created_at_ms)) return false;
    } else if (k == "updatedAtMs") {
      if (!ParseJsonInt64(src, pos, &r.updated_at_ms)) return false;
    } else if (k == "completedAtMs") {
      if (!ParseJsonInt64(src, pos, &r.completed_at_ms)) return false;
      r.has_completed_at = r.completed_at_ms > 0;
    } else if (k == "headers") {
      if (!ParseStringMap(src, pos, &r.headers)) return false;
    } else if (k == "metadata") {
      if (!ParseStringMap(src, pos, &r.metadata)) return false;
    } else if (k == "notificationConfig") {
      if (!ParseNotificationConfig(src, pos, &r.notification_config))
        return false;
    } else if (k == "hasMultipartOverride") {
      if (!ParseJsonBool(src, pos, &r.has_multipart_override)) return false;
    } else if (k == "multipartConfig") {
      if (!ParseMultipartConfig(src, pos, &r.multipart_config)) return false;
    } else if (k == "hasMaxBytesPerSecond") {
      if (!ParseJsonBool(src, pos, &r.has_max_bytes_per_second)) return false;
    } else if (k == "maxBytesPerSecond") {
      if (!ParseJsonInt64(src, pos, &r.max_bytes_per_second)) return false;
    } else if (k == "hasRetryBaseDelayMs") {
      if (!ParseJsonBool(src, pos, &r.has_retry_base_delay_ms)) return false;
    } else if (k == "retryBaseDelayMs") {
      if (!ParseJsonInt64(src, pos, &r.retry_base_delay_ms)) return false;
    } else if (k == "hasExpectedFileSize") {
      if (!ParseJsonBool(src, pos, &r.has_expected_file_size)) return false;
    } else if (k == "expectedFileSize") {
      if (!ParseJsonInt64(src, pos, &r.expected_file_size)) return false;
    } else if (k == "error") {
      if (!ParseErrorRecord(src, pos, &r.error)) return false;
    } else {
      if (!SkipJsonValue(src, pos)) return false;
    }
    SkipWs(src, pos);
    if (pos < src.size() && src[pos] == ',') {
      ++pos;
      continue;
    }
    if (!ConsumeChar(src, pos, '}')) return false;
    *out = std::move(r);
    return true;
  }
  return false;
}

std::vector<TaskRecord> LoadLegacyTsv(const std::string& tsv_path) {
  std::vector<TaskRecord> out;
  std::ifstream ifs(fs::u8path(tsv_path));
  if (!ifs.is_open()) return out;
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
    r.group = cols[6];
    r.priority = cols[7];
    if (!DownloadFileHelper::TryParseInt64(cols[8], &r.downloaded_bytes) ||
        !DownloadFileHelper::TryParseInt64(cols[9], &r.total_bytes) ||
        !DownloadFileHelper::TryParseInt64(cols[10], &r.created_at_ms) ||
        !DownloadFileHelper::TryParseInt64(cols[11], &r.updated_at_ms)) {
      continue;
    }
    out.push_back(std::move(r));
  }
  return out;
}

}  // namespace

bool TaskPersistenceStore::SaveTasks(
    const std::string& json_path,
    const std::map<std::string, TaskRecord>& tasks) {
  fs::path dest_path = fs::u8path(json_path);
  fs::path tmp_path = fs::u8path(json_path + ".tmp");
  std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
  if (!ofs.is_open()) return false;

  ofs << "[";
  bool first = true;
  for (const auto& kv : tasks) {
    const TaskRecord& r = kv.second;
    if (!first) ofs << ",";
    first = false;
    ofs << "{"
        << "\"taskId\":\"" << JsonEscape(r.task_id) << "\","
        << "\"url\":\"" << JsonEscape(r.url) << "\","
        << "\"method\":\"" << JsonEscape(r.method) << "\","
        << "\"postBody\":\"" << JsonEscape(r.post_body) << "\","
        << "\"saveDirectory\":\"" << JsonEscape(r.save_directory) << "\","
        << "\"fileName\":\"" << JsonEscape(r.file_name) << "\","
        << "\"savePath\":\"" << JsonEscape(r.save_path) << "\","
        << "\"status\":\"" << JsonEscape(r.status) << "\","
        << "\"group\":\"" << JsonEscape(r.group) << "\","
        << "\"priority\":\"" << JsonEscape(r.priority) << "\","
        << "\"conflictResolution\":\"" << JsonEscape(r.conflict_resolution)
        << "\","
        << "\"downloadedBytes\":" << r.downloaded_bytes << ","
        << "\"totalBytes\":" << r.total_bytes << ","
        << "\"retryCount\":" << r.retry_count << ","
        << "\"maxRetries\":" << r.max_retries << ","
        << "\"supportsResume\":" << (r.supports_resume ? "true" : "false")
        << ","
        << "\"allowPause\":" << (r.allow_pause ? "true" : "false") << ","
        << "\"requiresUnmeteredNetwork\":"
        << (r.requires_unmetered_network ? "true" : "false") << ","
        << "\"expectedChecksum\":\"" << JsonEscape(r.expected_checksum) << "\","
        << "\"checksumAlgorithm\":\"" << JsonEscape(r.checksum_algorithm)
        << "\","
        << "\"computedChecksum\":\"" << JsonEscape(r.computed_checksum) << "\","
        << "\"mimeType\":\"" << JsonEscape(r.mime_type) << "\","
        << "\"etag\":\"" << JsonEscape(r.etag) << "\","
        << "\"lastModified\":\"" << JsonEscape(r.last_modified) << "\","
        << "\"createdAtMs\":" << r.created_at_ms << ","
        << "\"updatedAtMs\":" << r.updated_at_ms << ","
        << "\"completedAtMs\":" << r.completed_at_ms << ","
        << "\"headers\":";
    WriteStringMap(ofs, r.headers);
    ofs << ",\"metadata\":";
    WriteStringMap(ofs, r.metadata);
    ofs << ",\"notificationConfig\":{"
        << "\"enabled\":" << (r.notification_config.enabled ? "true" : "false")
        << ",\"title\":\"" << JsonEscape(r.notification_config.title) << "\""
        << ",\"runningBody\":\""
        << JsonEscape(r.notification_config.running_body) << "\""
        << ",\"completedBody\":\""
        << JsonEscape(r.notification_config.completed_body) << "\""
        << ",\"failedBody\":\"" << JsonEscape(r.notification_config.failed_body)
        << "\""
        << ",\"showProgress\":"
        << (r.notification_config.show_progress ? "true" : "false") << "},"
        << "\"hasMultipartOverride\":"
        << (r.has_multipart_override ? "true" : "false") << ","
        << "\"multipartConfig\":{"
        << "\"enabled\":" << (r.multipart_config.enabled ? "true" : "false")
        << ",\"threadsPerTask\":" << r.multipart_config.threads_per_task
        << ",\"minFileSizeBytes\":" << r.multipart_config.min_file_size_bytes
        << ",\"minChunkSizeBytes\":" << r.multipart_config.min_chunk_size_bytes
        << ",\"maxChunkSizeBytes\":" << r.multipart_config.max_chunk_size_bytes
        << ",\"probeStrategy\":\""
        << JsonEscape(r.multipart_config.probe_strategy) << "\""
        << ",\"chunkMaxRetries\":" << r.multipart_config.chunk_max_retries
        << ",\"retryBaseDelayMs\":" << r.multipart_config.retry_base_delay_ms
        << ",\"retryMaxDelayMs\":" << r.multipart_config.retry_max_delay_ms
        << ",\"fallbackToSingleStream\":"
        << (r.multipart_config.fallback_to_single_stream ? "true" : "false")
        << ",\"validateRangeConsistency\":"
        << (r.multipart_config.validate_range_consistency ? "true" : "false")
        << ",\"preallocateFile\":"
        << (r.multipart_config.preallocate_file ? "true" : "false") << "},"
        << "\"hasMaxBytesPerSecond\":"
        << (r.has_max_bytes_per_second ? "true" : "false") << ","
        << "\"maxBytesPerSecond\":" << r.max_bytes_per_second << ","
        << "\"hasRetryBaseDelayMs\":"
        << (r.has_retry_base_delay_ms ? "true" : "false") << ","
        << "\"retryBaseDelayMs\":" << r.retry_base_delay_ms << ","
        << "\"hasExpectedFileSize\":"
        << (r.has_expected_file_size ? "true" : "false") << ","
        << "\"expectedFileSize\":" << r.expected_file_size << ","
        << "\"error\":{"
        << "\"hasError\":" << (r.error.has_error ? "true" : "false")
        << ",\"code\":\"" << JsonEscape(r.error.code) << "\""
        << ",\"message\":\"" << JsonEscape(r.error.message) << "\""
        << ",\"httpStatusCode\":" << r.error.http_status_code
        << ",\"hasHttpStatus\":"
        << (r.error.has_http_status ? "true" : "false")
        << ",\"isRecoverable\":"
        << (r.error.is_recoverable ? "true" : "false") << "}}";
  }
  ofs << "]";
  ofs.flush();
  const bool write_ok = ofs.good();
  ofs.close();
  if (!write_ok) {
    std::error_code ec;
    fs::remove(tmp_path, ec);
    return false;
  }
  if (!::MoveFileExW(tmp_path.c_str(), dest_path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    std::error_code ec;
    fs::remove(dest_path, ec);
    fs::rename(tmp_path, dest_path, ec);
    return !ec;
  }
  return true;
}

std::vector<TaskRecord> TaskPersistenceStore::LoadTasks(
    const std::string& json_path,
    const std::string& legacy_tsv_path) {
  std::error_code ec;
  fs::path jp = fs::u8path(json_path);
  if (!fs::exists(jp, ec)) {
    if (!legacy_tsv_path.empty() && fs::exists(fs::u8path(legacy_tsv_path), ec)) {
      return LoadLegacyTsv(legacy_tsv_path);
    }
    return {};
  }

  std::ifstream ifs(jp, std::ios::binary);
  if (!ifs.is_open()) return {};
  std::ostringstream ss;
  ss << ifs.rdbuf();
  const std::string src = ss.str();

  std::vector<TaskRecord> out;
  size_t pos = 0;
  if (!ConsumeChar(src, pos, '[')) return out;
  SkipWs(src, pos);
  if (pos < src.size() && src[pos] == ']') return out;
  while (pos < src.size()) {
    TaskRecord rec;
    if (!ParseTaskObject(src, pos, &rec)) break;
    if (!rec.task_id.empty()) {
      out.push_back(std::move(rec));
    }
    SkipWs(src, pos);
    if (pos < src.size() && src[pos] == ',') {
      ++pos;
      continue;
    }
    break;
  }
  return out;
}

}  // namespace xue_hua_navite_background_downloader
