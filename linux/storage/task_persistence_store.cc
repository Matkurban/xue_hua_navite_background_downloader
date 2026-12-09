#include "storage/task_persistence_store.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

#include "storage/download_file_helper.h"

namespace xue_hua_linux_downloader {

namespace fs = std::filesystem;

namespace {

std::string EscapeJson(const std::string& input) {
  std::string out;
  out.reserve(input.size() + 8);
  for (unsigned char ch : input) {
    switch (ch) {
      case '\"':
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
        if (ch < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(ch));
          out += buf;
        } else {
          out.push_back(static_cast<char>(ch));
        }
        break;
    }
  }
  return out;
}

void AppendJsonString(std::ostringstream& oss, const std::string& s) {
  oss << "\"" << EscapeJson(s) << "\"";
}

void AppendJsonStringMap(std::ostringstream& oss,
                         const std::map<std::string, std::string>& m) {
  oss << "{";
  bool first = true;
  for (const auto& kv : m) {
    if (!first) oss << ",";
    first = false;
    AppendJsonString(oss, kv.first);
    oss << ":";
    AppendJsonString(oss, kv.second);
  }
  oss << "}";
}

void SkipWs(const std::string& s, size_t* pos) {
  while (*pos < s.size() &&
         std::isspace(static_cast<unsigned char>(s[*pos]))) {
    ++(*pos);
  }
}

bool ParseJsonString(const std::string& s, size_t* pos, std::string* out) {
  SkipWs(s, pos);
  if (*pos >= s.size() || s[*pos] != '"') return false;
  ++(*pos);
  std::string res;
  while (*pos < s.size()) {
    char c = s[(*pos)++];
    if (c == '"') {
      *out = std::move(res);
      return true;
    }
    if (c == '\\') {
      if (*pos >= s.size()) return false;
      char esc = s[(*pos)++];
      switch (esc) {
        case '"':
          res.push_back('"');
          break;
        case '\\':
          res.push_back('\\');
          break;
        case '/':
          res.push_back('/');
          break;
        case 'b':
          res.push_back('\b');
          break;
        case 'f':
          res.push_back('\f');
          break;
        case 'n':
          res.push_back('\n');
          break;
        case 'r':
          res.push_back('\r');
          break;
        case 't':
          res.push_back('\t');
          break;
        case 'u': {
          if (*pos + 4 > s.size()) return false;
          unsigned code = 0;
          for (int i = 0; i < 4; ++i) {
            char h = s[(*pos)++];
            code <<= 4;
            if (h >= '0' && h <= '9') {
              code |= static_cast<unsigned>(h - '0');
            } else if (h >= 'a' && h <= 'f') {
              code |= static_cast<unsigned>(10 + h - 'a');
            } else if (h >= 'A' && h <= 'F') {
              code |= static_cast<unsigned>(10 + h - 'A');
            } else {
              return false;
            }
          }
          if (code < 0x80) {
            res.push_back(static_cast<char>(code));
          } else if (code < 0x800) {
            res.push_back(static_cast<char>(0xC0 | (code >> 6)));
            res.push_back(static_cast<char>(0x80 | (code & 0x3F)));
          } else {
            res.push_back(static_cast<char>(0xE0 | (code >> 12)));
            res.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            res.push_back(static_cast<char>(0x80 | (code & 0x3F)));
          }
          break;
        }
        default:
          res.push_back(esc);
          break;
      }
    } else {
      res.push_back(c);
    }
  }
  return false;
}

bool ParseJsonInt64(const std::string& s, size_t* pos, int64_t* out) {
  SkipWs(s, pos);
  if (*pos >= s.size()) return false;
  const size_t start = *pos;
  if (s[*pos] == '-') ++(*pos);
  if (*pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[*pos]))) {
    *pos = start;
    return false;
  }
  while (*pos < s.size() && std::isdigit(static_cast<unsigned char>(s[*pos]))) {
    ++(*pos);
  }
  return DownloadFileHelper::TryParseInt64(s.substr(start, *pos - start), out);
}

bool ParseJsonDouble(const std::string& s, size_t* pos, double* out) {
  SkipWs(s, pos);
  if (*pos >= s.size()) return false;
  const char* begin = s.c_str() + *pos;
  char* end = nullptr;
  const double val = std::strtod(begin, &end);
  if (end == begin) return false;
  *pos = static_cast<size_t>(end - s.c_str());
  *out = val;
  return true;
}

bool ParseJsonBool(const std::string& s, size_t* pos, bool* out) {
  SkipWs(s, pos);
  if (s.compare(*pos, 4, "true") == 0) {
    *pos += 4;
    *out = true;
    return true;
  }
  if (s.compare(*pos, 5, "false") == 0) {
    *pos += 5;
    *out = false;
    return true;
  }
  return false;
}

bool SkipJsonValue(const std::string& s, size_t* pos) {
  SkipWs(s, pos);
  if (*pos >= s.size()) return false;
  char c = s[*pos];
  if (c == '"') {
    std::string dummy;
    return ParseJsonString(s, pos, &dummy);
  }
  if (c == '{') {
    ++(*pos);
    SkipWs(s, pos);
    if (*pos < s.size() && s[*pos] == '}') {
      ++(*pos);
      return true;
    }
    while (*pos < s.size()) {
      std::string k;
      if (!ParseJsonString(s, pos, &k)) return false;
      SkipWs(s, pos);
      if (*pos >= s.size() || s[*pos] != ':') return false;
      ++(*pos);
      if (!SkipJsonValue(s, pos)) return false;
      SkipWs(s, pos);
      if (*pos < s.size() && s[*pos] == ',') {
        ++(*pos);
        continue;
      }
      if (*pos < s.size() && s[*pos] == '}') {
        ++(*pos);
        return true;
      }
      return false;
    }
    return false;
  }
  if (c == '[') {
    ++(*pos);
    SkipWs(s, pos);
    if (*pos < s.size() && s[*pos] == ']') {
      ++(*pos);
      return true;
    }
    while (*pos < s.size()) {
      if (!SkipJsonValue(s, pos)) return false;
      SkipWs(s, pos);
      if (*pos < s.size() && s[*pos] == ',') {
        ++(*pos);
        continue;
      }
      if (*pos < s.size() && s[*pos] == ']') {
        ++(*pos);
        return true;
      }
      return false;
    }
    return false;
  }
  if (s.compare(*pos, 4, "true") == 0) {
    *pos += 4;
    return true;
  }
  if (s.compare(*pos, 5, "false") == 0) {
    *pos += 5;
    return true;
  }
  if (s.compare(*pos, 4, "null") == 0) {
    *pos += 4;
    return true;
  }
  double dummy = 0.0;
  return ParseJsonDouble(s, pos, &dummy);
}

bool ParseJsonStringMap(const std::string& s, size_t* pos,
                        std::map<std::string, std::string>* out) {
  SkipWs(s, pos);
  if (*pos >= s.size() || s[*pos] != '{') return false;
  ++(*pos);
  out->clear();
  SkipWs(s, pos);
  if (*pos < s.size() && s[*pos] == '}') {
    ++(*pos);
    return true;
  }
  while (*pos < s.size()) {
    std::string k;
    if (!ParseJsonString(s, pos, &k)) return false;
    SkipWs(s, pos);
    if (*pos >= s.size() || s[*pos] != ':') return false;
    ++(*pos);
    std::string v;
    if (!ParseJsonString(s, pos, &v)) return false;
    (*out)[k] = v;
    SkipWs(s, pos);
    if (*pos < s.size() && s[*pos] == ',') {
      ++(*pos);
      continue;
    }
    if (*pos < s.size() && s[*pos] == '}') {
      ++(*pos);
      return true;
    }
    return false;
  }
  return false;
}

bool ParseMultipartConfig(const std::string& s, size_t* pos,
                          MultipartConfigRecord* out) {
  SkipWs(s, pos);
  if (*pos >= s.size() || s[*pos] != '{') return false;
  ++(*pos);
  SkipWs(s, pos);
  if (*pos < s.size() && s[*pos] == '}') {
    ++(*pos);
    return true;
  }
  while (*pos < s.size()) {
    std::string k;
    if (!ParseJsonString(s, pos, &k)) return false;
    SkipWs(s, pos);
    if (*pos >= s.size() || s[*pos] != ':') return false;
    ++(*pos);
    bool ok = true;
    int64_t iv = 0;
    if (k == "enabled") {
      ok = ParseJsonBool(s, pos, &out->enabled);
    } else if (k == "threadsPerTask") {
      ok = ParseJsonInt64(s, pos, &iv);
      if (ok) out->threads_per_task = std::clamp<int>(static_cast<int>(iv), 1, 16);
    } else if (k == "minFileSizeBytes") {
      ok = ParseJsonInt64(s, pos, &out->min_file_size_bytes);
    } else if (k == "minChunkSizeBytes") {
      ok = ParseJsonInt64(s, pos, &out->min_chunk_size_bytes);
    } else if (k == "maxChunkSizeBytes") {
      ok = ParseJsonInt64(s, pos, &out->max_chunk_size_bytes);
    } else if (k == "probeStrategy") {
      ok = ParseJsonString(s, pos, &out->probe_strategy);
    } else if (k == "chunkMaxRetries") {
      ok = ParseJsonInt64(s, pos, &iv);
      if (ok) out->chunk_max_retries = std::max<int>(0, static_cast<int>(iv));
    } else if (k == "retryBaseDelayMs") {
      ok = ParseJsonInt64(s, pos, &out->retry_base_delay_ms);
    } else if (k == "retryMaxDelayMs") {
      ok = ParseJsonInt64(s, pos, &out->retry_max_delay_ms);
    } else if (k == "fallbackToSingleStream") {
      ok = ParseJsonBool(s, pos, &out->fallback_to_single_stream);
    } else if (k == "validateRangeConsistency") {
      ok = ParseJsonBool(s, pos, &out->validate_range_consistency);
    } else if (k == "preallocateFile") {
      ok = ParseJsonBool(s, pos, &out->preallocate_file);
    } else {
      ok = SkipJsonValue(s, pos);
    }
    if (!ok) return false;
    SkipWs(s, pos);
    if (*pos < s.size() && s[*pos] == ',') {
      ++(*pos);
      continue;
    }
    if (*pos < s.size() && s[*pos] == '}') {
      ++(*pos);
      return true;
    }
    return false;
  }
  return false;
}

bool ParseChunkObject(const std::string& s, size_t* pos, ChunkRecord* out) {
  SkipWs(s, pos);
  if (*pos >= s.size() || s[*pos] != '{') return false;
  ++(*pos);
  SkipWs(s, pos);
  if (*pos < s.size() && s[*pos] == '}') {
    ++(*pos);
    return true;
  }
  while (*pos < s.size()) {
    std::string k;
    if (!ParseJsonString(s, pos, &k)) return false;
    SkipWs(s, pos);
    if (*pos >= s.size() || s[*pos] != ':') return false;
    ++(*pos);
    bool ok = true;
    int64_t iv = 0;
    if (k == "index") {
      ok = ParseJsonInt64(s, pos, &iv);
      if (ok) out->index = static_cast<int>(iv);
    } else if (k == "startByte") {
      ok = ParseJsonInt64(s, pos, &out->start_byte);
    } else if (k == "endByte") {
      ok = ParseJsonInt64(s, pos, &out->end_byte);
    } else if (k == "downloadedBytes") {
      ok = ParseJsonInt64(s, pos, &out->downloaded_bytes);
    } else if (k == "status") {
      ok = ParseJsonString(s, pos, &out->status);
    } else if (k == "retryCount") {
      ok = ParseJsonInt64(s, pos, &iv);
      if (ok) out->retry_count = static_cast<int>(iv);
    } else {
      ok = SkipJsonValue(s, pos);
    }
    if (!ok) return false;
    SkipWs(s, pos);
    if (*pos < s.size() && s[*pos] == ',') {
      ++(*pos);
      continue;
    }
    if (*pos < s.size() && s[*pos] == '}') {
      ++(*pos);
      return true;
    }
    return false;
  }
  return false;
}

bool ParseTaskObject(const std::string& s, size_t* pos, LinuxTaskRecord* out) {
  SkipWs(s, pos);
  if (*pos >= s.size() || s[*pos] != '{') return false;
  ++(*pos);
  SkipWs(s, pos);
  if (*pos < s.size() && s[*pos] == '}') {
    ++(*pos);
    return true;
  }
  while (*pos < s.size()) {
    std::string k;
    if (!ParseJsonString(s, pos, &k)) return false;
    SkipWs(s, pos);
    if (*pos >= s.size() || s[*pos] != ':') return false;
    ++(*pos);
    bool ok = true;
    int64_t iv = 0;
    if (k == "taskId") {
      ok = ParseJsonString(s, pos, &out->task_id);
    } else if (k == "url") {
      ok = ParseJsonString(s, pos, &out->url);
    } else if (k == "saveDirectory") {
      ok = ParseJsonString(s, pos, &out->save_directory);
    } else if (k == "fileName") {
      ok = ParseJsonString(s, pos, &out->file_name);
    } else if (k == "savePath") {
      ok = ParseJsonString(s, pos, &out->save_path);
    } else if (k == "status") {
      ok = ParseJsonString(s, pos, &out->status);
    } else if (k == "group") {
      ok = ParseJsonString(s, pos, &out->group);
    } else if (k == "priority") {
      ok = ParseJsonString(s, pos, &out->priority);
    } else if (k == "conflictResolution") {
      ok = ParseJsonString(s, pos, &out->conflict_resolution);
    } else if (k == "method") {
      ok = ParseJsonString(s, pos, &out->method);
    } else if (k == "postBody") {
      ok = ParseJsonString(s, pos, &out->post_body);
    } else if (k == "downloadedBytes") {
      ok = ParseJsonInt64(s, pos, &out->downloaded_bytes);
    } else if (k == "totalBytes") {
      ok = ParseJsonInt64(s, pos, &out->total_bytes);
    } else if (k == "progress") {
      ok = ParseJsonDouble(s, pos, &out->progress);
    } else if (k == "retryCount") {
      ok = ParseJsonInt64(s, pos, &iv);
      if (ok) out->retry_count = static_cast<int>(iv);
    } else if (k == "maxRetries") {
      ok = ParseJsonInt64(s, pos, &iv);
      if (ok) out->max_retries = static_cast<int>(iv);
    } else if (k == "supportsResume") {
      ok = ParseJsonBool(s, pos, &out->supports_resume);
    } else if (k == "allowPause") {
      ok = ParseJsonBool(s, pos, &out->allow_pause);
    } else if (k == "requiresUnmeteredNetwork") {
      ok = ParseJsonBool(s, pos, &out->requires_unmetered_network);
    } else if (k == "expectedChecksum") {
      ok = ParseJsonString(s, pos, &out->expected_checksum);
    } else if (k == "checksumAlgorithm") {
      ok = ParseJsonString(s, pos, &out->checksum_algorithm);
    } else if (k == "computedChecksum") {
      ok = ParseJsonString(s, pos, &out->computed_checksum);
    } else if (k == "etag") {
      ok = ParseJsonString(s, pos, &out->etag);
    } else if (k == "lastModified") {
      ok = ParseJsonString(s, pos, &out->last_modified);
    } else if (k == "mimeType") {
      ok = ParseJsonString(s, pos, &out->mime_type);
    } else if (k == "errorCode") {
      ok = ParseJsonString(s, pos, &out->error_code);
    } else if (k == "errorMessage") {
      ok = ParseJsonString(s, pos, &out->error_message);
    } else if (k == "httpStatusCode") {
      ok = ParseJsonInt64(s, pos, &iv);
      if (ok) out->http_status_code = static_cast<int>(iv);
    } else if (k == "errorRecoverable") {
      ok = ParseJsonBool(s, pos, &out->error_recoverable);
    } else if (k == "createdAtMs") {
      ok = ParseJsonInt64(s, pos, &out->created_at_ms);
    } else if (k == "updatedAtMs") {
      ok = ParseJsonInt64(s, pos, &out->updated_at_ms);
    } else if (k == "completedAtMs") {
      ok = ParseJsonInt64(s, pos, &out->completed_at_ms);
    } else if (k == "headers") {
      ok = ParseJsonStringMap(s, pos, &out->headers);
    } else if (k == "metadata") {
      ok = ParseJsonStringMap(s, pos, &out->metadata);
    } else if (k == "notifyEnabled") {
      ok = ParseJsonBool(s, pos, &out->notify_enabled);
    } else if (k == "notifyTitle") {
      ok = ParseJsonString(s, pos, &out->notify_title);
    } else if (k == "notifyRunningBody") {
      ok = ParseJsonString(s, pos, &out->notify_running_body);
    } else if (k == "notifyCompletedBody") {
      ok = ParseJsonString(s, pos, &out->notify_completed_body);
    } else if (k == "notifyFailedBody") {
      ok = ParseJsonString(s, pos, &out->notify_failed_body);
    } else if (k == "notifyShowProgress") {
      ok = ParseJsonBool(s, pos, &out->notify_show_progress);
    } else if (k == "hasMultipartOverride") {
      ok = ParseJsonBool(s, pos, &out->has_multipart_override);
    } else if (k == "multipartConfig") {
      ok = ParseMultipartConfig(s, pos, &out->multipart_config);
    } else if (k == "hasMaxBytesPerSecond") {
      ok = ParseJsonBool(s, pos, &out->has_max_bytes_per_second);
    } else if (k == "maxBytesPerSecond") {
      ok = ParseJsonInt64(s, pos, &out->max_bytes_per_second);
    } else if (k == "hasRetryBaseDelayMs") {
      ok = ParseJsonBool(s, pos, &out->has_retry_base_delay_ms);
    } else if (k == "retryBaseDelayMs") {
      ok = ParseJsonInt64(s, pos, &out->retry_base_delay_ms);
    } else if (k == "hasExpectedFileSize") {
      ok = ParseJsonBool(s, pos, &out->has_expected_file_size);
    } else if (k == "expectedFileSize") {
      ok = ParseJsonInt64(s, pos, &out->expected_file_size);
    } else if (k == "isMultipart") {
      ok = ParseJsonBool(s, pos, &out->is_multipart);
    } else if (k == "chunkCount") {
      ok = ParseJsonInt64(s, pos, &iv);
      if (ok) out->chunk_count = std::max<int>(1, static_cast<int>(iv));
    } else if (k == "chunks") {
      SkipWs(s, pos);
      if (*pos >= s.size() || s[*pos] != '[') return false;
      ++(*pos);
      out->chunks.clear();
      SkipWs(s, pos);
      if (*pos < s.size() && s[*pos] == ']') {
        ++(*pos);
      } else {
        while (*pos < s.size()) {
          ChunkRecord c;
          if (!ParseChunkObject(s, pos, &c)) return false;
          out->chunks.push_back(std::move(c));
          SkipWs(s, pos);
          if (*pos < s.size() && s[*pos] == ',') {
            ++(*pos);
            continue;
          }
          if (*pos < s.size() && s[*pos] == ']') {
            ++(*pos);
            break;
          }
          return false;
        }
      }
    } else {
      ok = SkipJsonValue(s, pos);
    }
    if (!ok) return false;
    SkipWs(s, pos);
    if (*pos < s.size() && s[*pos] == ',') {
      ++(*pos);
      continue;
    }
    if (*pos < s.size() && s[*pos] == '}') {
      ++(*pos);
      return true;
    }
    return false;
  }
  return false;
}

std::string UnescapeTsv(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size()) {
      char n = s[++i];
      if (n == 't') out.push_back('\t');
      else if (n == 'n') out.push_back('\n');
      else if (n == 'r') out.push_back('\r');
      else out.push_back(n);
    } else {
      out.push_back(s[i]);
    }
  }
  return out;
}

bool LoadLegacyTsv(const fs::path& legacy_path,
                   std::map<std::string, LinuxTaskRecord>* out_tasks) {
  std::ifstream ifs(legacy_path);
  if (!ifs.is_open()) return false;
  std::string line;
  while (std::getline(ifs, line)) {
    if (line.empty()) continue;
    std::vector<std::string> cols;
    std::stringstream ss(line);
    std::string item;
    while (std::getline(ss, item, '\t')) {
      cols.push_back(UnescapeTsv(item));
    }
    if (cols.size() < 17) continue;
    LinuxTaskRecord t;
    t.task_id = cols[0];
    t.url = cols[1];
    t.save_directory = cols[2];
    t.file_name = cols[3];
    t.save_path = cols[4];
    t.status = cols[5];
    t.group = cols[6];
    t.priority = cols[7];
    t.conflict_resolution = cols[8];
    int64_t parsed_i64 = 0;
    if (DownloadFileHelper::TryParseInt64(cols[9], &parsed_i64)) {
      t.downloaded_bytes = parsed_i64;
    }
    if (DownloadFileHelper::TryParseInt64(cols[10], &parsed_i64)) {
      t.total_bytes = parsed_i64;
    }
    if (DownloadFileHelper::TryParseInt64(cols[11], &parsed_i64)) {
      t.retry_count = static_cast<int>(parsed_i64);
    }
    if (DownloadFileHelper::TryParseInt64(cols[12], &parsed_i64)) {
      t.max_retries = static_cast<int>(parsed_i64);
    }
    t.expected_checksum = cols[13];
    t.checksum_algorithm = cols[14];
    t.computed_checksum = cols[15];
    if (DownloadFileHelper::TryParseInt64(cols[16], &parsed_i64)) {
      t.created_at_ms = parsed_i64;
    }
    if (cols.size() > 17 &&
        DownloadFileHelper::TryParseInt64(cols[17], &parsed_i64)) {
      t.updated_at_ms = parsed_i64;
    } else {
      t.updated_at_ms = t.created_at_ms;
    }
    if (t.total_bytes > 0) {
      t.progress = std::clamp(
          static_cast<double>(t.downloaded_bytes) /
              static_cast<double>(t.total_bytes),
          0.0, 1.0);
    }
    if (!t.task_id.empty()) {
      (*out_tasks)[t.task_id] = std::move(t);
    }
  }
  return true;
}

}  // namespace

bool TaskPersistenceStore::SaveTasks(
    const fs::path& json_path,
    const std::map<std::string, LinuxTaskRecord>& tasks) {
  std::error_code ec;
  fs::create_directories(json_path.parent_path(), ec);
  std::ostringstream oss;
  oss << "{\"version\":1,\"tasks\":[";
  bool first_task = true;
  for (const auto& kv : tasks) {
    const auto& t = kv.second;
    if (!first_task) oss << ",";
    first_task = false;
    oss << "{";
    oss << "\"taskId\":";
    AppendJsonString(oss, t.task_id);
    oss << ",\"url\":";
    AppendJsonString(oss, t.url);
    oss << ",\"saveDirectory\":";
    AppendJsonString(oss, t.save_directory);
    oss << ",\"fileName\":";
    AppendJsonString(oss, t.file_name);
    oss << ",\"savePath\":";
    AppendJsonString(oss, t.save_path);
    oss << ",\"status\":";
    AppendJsonString(oss, t.status);
    oss << ",\"group\":";
    AppendJsonString(oss, t.group);
    oss << ",\"priority\":";
    AppendJsonString(oss, t.priority);
    oss << ",\"conflictResolution\":";
    AppendJsonString(oss, t.conflict_resolution);
    oss << ",\"method\":";
    AppendJsonString(oss, t.method);
    oss << ",\"postBody\":";
    AppendJsonString(oss, t.post_body);
    oss << ",\"downloadedBytes\":" << t.downloaded_bytes;
    oss << ",\"totalBytes\":" << t.total_bytes;
    oss << ",\"progress\":" << t.progress;
    oss << ",\"retryCount\":" << t.retry_count;
    oss << ",\"maxRetries\":" << t.max_retries;
    oss << ",\"supportsResume\":" << (t.supports_resume ? "true" : "false");
    oss << ",\"allowPause\":" << (t.allow_pause ? "true" : "false");
    oss << ",\"requiresUnmeteredNetwork\":"
        << (t.requires_unmetered_network ? "true" : "false");
    oss << ",\"expectedChecksum\":";
    AppendJsonString(oss, t.expected_checksum);
    oss << ",\"checksumAlgorithm\":";
    AppendJsonString(oss, t.checksum_algorithm);
    oss << ",\"computedChecksum\":";
    AppendJsonString(oss, t.computed_checksum);
    oss << ",\"etag\":";
    AppendJsonString(oss, t.etag);
    oss << ",\"lastModified\":";
    AppendJsonString(oss, t.last_modified);
    oss << ",\"mimeType\":";
    AppendJsonString(oss, t.mime_type);
    oss << ",\"errorCode\":";
    AppendJsonString(oss, t.error_code);
    oss << ",\"errorMessage\":";
    AppendJsonString(oss, t.error_message);
    oss << ",\"httpStatusCode\":" << t.http_status_code;
    oss << ",\"errorRecoverable\":" << (t.error_recoverable ? "true" : "false");
    oss << ",\"createdAtMs\":" << t.created_at_ms;
    oss << ",\"updatedAtMs\":" << t.updated_at_ms;
    oss << ",\"completedAtMs\":" << t.completed_at_ms;
    oss << ",\"headers\":";
    AppendJsonStringMap(oss, t.headers);
    oss << ",\"metadata\":";
    AppendJsonStringMap(oss, t.metadata);
    oss << ",\"notifyEnabled\":" << (t.notify_enabled ? "true" : "false");
    oss << ",\"notifyTitle\":";
    AppendJsonString(oss, t.notify_title);
    oss << ",\"notifyRunningBody\":";
    AppendJsonString(oss, t.notify_running_body);
    oss << ",\"notifyCompletedBody\":";
    AppendJsonString(oss, t.notify_completed_body);
    oss << ",\"notifyFailedBody\":";
    AppendJsonString(oss, t.notify_failed_body);
    oss << ",\"notifyShowProgress\":"
        << (t.notify_show_progress ? "true" : "false");
    oss << ",\"hasMultipartOverride\":"
        << (t.has_multipart_override ? "true" : "false");
    oss << ",\"multipartConfig\":{"
        << "\"enabled\":" << (t.multipart_config.enabled ? "true" : "false")
        << ",\"threadsPerTask\":" << t.multipart_config.threads_per_task
        << ",\"minFileSizeBytes\":" << t.multipart_config.min_file_size_bytes
        << ",\"minChunkSizeBytes\":" << t.multipart_config.min_chunk_size_bytes
        << ",\"maxChunkSizeBytes\":" << t.multipart_config.max_chunk_size_bytes
        << ",\"probeStrategy\":";
    AppendJsonString(oss, t.multipart_config.probe_strategy);
    oss << ",\"chunkMaxRetries\":" << t.multipart_config.chunk_max_retries
        << ",\"retryBaseDelayMs\":" << t.multipart_config.retry_base_delay_ms
        << ",\"retryMaxDelayMs\":" << t.multipart_config.retry_max_delay_ms
        << ",\"fallbackToSingleStream\":"
        << (t.multipart_config.fallback_to_single_stream ? "true" : "false")
        << ",\"validateRangeConsistency\":"
        << (t.multipart_config.validate_range_consistency ? "true" : "false")
        << ",\"preallocateFile\":"
        << (t.multipart_config.preallocate_file ? "true" : "false") << "}";
    oss << ",\"hasMaxBytesPerSecond\":"
        << (t.has_max_bytes_per_second ? "true" : "false");
    oss << ",\"maxBytesPerSecond\":" << t.max_bytes_per_second;
    oss << ",\"hasRetryBaseDelayMs\":"
        << (t.has_retry_base_delay_ms ? "true" : "false");
    oss << ",\"retryBaseDelayMs\":" << t.retry_base_delay_ms;
    oss << ",\"hasExpectedFileSize\":"
        << (t.has_expected_file_size ? "true" : "false");
    oss << ",\"expectedFileSize\":" << t.expected_file_size;
    oss << ",\"isMultipart\":" << (t.is_multipart ? "true" : "false");
    oss << ",\"chunkCount\":" << t.chunk_count;
    oss << ",\"chunks\":[";
    for (size_t i = 0; i < t.chunks.size(); ++i) {
      if (i > 0) oss << ",";
      const auto& c = t.chunks[i];
      oss << "{\"index\":" << c.index << ",\"startByte\":" << c.start_byte
          << ",\"endByte\":" << c.end_byte
          << ",\"downloadedBytes\":" << c.downloaded_bytes << ",\"status\":";
      AppendJsonString(oss, c.status);
      oss << ",\"retryCount\":" << c.retry_count << "}";
    }
    oss << "]}";
  }
  oss << "]}\n";

  const fs::path tmp_path(json_path.string() + ".tmp");
  {
    std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    const std::string data = oss.str();
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    ofs.flush();
    if (!ofs.good()) {
      ofs.close();
      fs::remove(tmp_path, ec);
      return false;
    }
  }
  fs::rename(tmp_path, json_path, ec);
  if (ec) {
    fs::remove(tmp_path, ec);
    return false;
  }
  return true;
}

bool TaskPersistenceStore::LoadTasks(
    const fs::path& json_path,
    const fs::path& legacy_tsv_path,
    std::map<std::string, LinuxTaskRecord>* out_tasks,
    bool* out_migrated_from_legacy) {
  if (!out_tasks) return false;
  if (out_migrated_from_legacy) *out_migrated_from_legacy = false;
  out_tasks->clear();

  std::error_code ec;
  if (fs::exists(json_path, ec)) {
    std::ifstream ifs(json_path, std::ios::binary);
    if (!ifs.is_open()) return false;
    std::ostringstream buffer;
    buffer << ifs.rdbuf();
    const std::string content = buffer.str();
    size_t pos = 0;
    SkipWs(content, &pos);
    if (pos >= content.size() || content[pos] != '{') return false;
    ++pos;
    SkipWs(content, &pos);
    while (pos < content.size() && content[pos] != '}') {
      std::string key;
      if (!ParseJsonString(content, &pos, &key)) return false;
      SkipWs(content, &pos);
      if (pos >= content.size() || content[pos] != ':') return false;
      ++pos;
      if (key == "tasks") {
        SkipWs(content, &pos);
        if (pos >= content.size() || content[pos] != '[') return false;
        ++pos;
        SkipWs(content, &pos);
        if (pos < content.size() && content[pos] == ']') {
          ++pos;
        } else {
          while (pos < content.size()) {
            LinuxTaskRecord task;
            if (!ParseTaskObject(content, &pos, &task)) return false;
            if (!task.task_id.empty()) {
              (*out_tasks)[task.task_id] = std::move(task);
            }
            SkipWs(content, &pos);
            if (pos < content.size() && content[pos] == ',') {
              ++pos;
              continue;
            }
            if (pos < content.size() && content[pos] == ']') {
              ++pos;
              break;
            }
            return false;
          }
        }
      } else {
        if (!SkipJsonValue(content, &pos)) return false;
      }
      SkipWs(content, &pos);
      if (pos < content.size() && content[pos] == ',') {
        ++pos;
        continue;
      }
      if (pos < content.size() && content[pos] == '}') {
        ++pos;
        break;
      }
      return false;
    }
    return true;
  }

  if (fs::exists(legacy_tsv_path, ec)) {
    if (LoadLegacyTsv(legacy_tsv_path, out_tasks)) {
      if (out_migrated_from_legacy) *out_migrated_from_legacy = true;
      return true;
    }
  }
  return false;
}

}  // namespace xue_hua_linux_downloader
