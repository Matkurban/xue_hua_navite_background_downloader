#include "storage/download_file_helper.h"

#include <cctype>
#include <charconv>

namespace xue_hua_linux_downloader {

namespace fs = std::filesystem;

namespace {

std::string TrimAsciiWhitespace(const std::string& s) {
  size_t start = 0;
  while (start < s.size() &&
         std::isspace(static_cast<unsigned char>(s[start]))) {
    ++start;
  }
  size_t end = s.size();
  while (end > start &&
         std::isspace(static_cast<unsigned char>(s[end - 1]))) {
    --end;
  }
  return s.substr(start, end - start);
}

bool HasPathConflict(const fs::path& candidate,
                     const std::set<std::string>& reserved_paths) {
  if (reserved_paths.count(DownloadFileHelper::NormalizePathKey(candidate)) >
      0) {
    return true;
  }
  std::error_code ec;
  const fs::path part(candidate.string() + ".part");
  const fs::path meta(candidate.string() + ".part.meta");
  return fs::exists(candidate, ec) || fs::exists(part, ec) ||
         fs::exists(meta, ec);
}

}  // namespace

std::string DownloadFileHelper::NormalizePathKey(const fs::path& path) {
  return path.lexically_normal().string();
}

std::string DownloadFileHelper::SanitizeFileName(const std::string& name,
                                                 int64_t now_ms) {
  std::string out;
  out.reserve(name.size());
  for (unsigned char ch : name) {
    if (ch < 0x20 || ch == 0x7F) {
      continue;
    }
    if (ch == '\\' || ch == '/' || ch == ':' || ch == '*' || ch == '?' ||
        ch == '"' || ch == '<' || ch == '>' || ch == '|') {
      out.push_back('_');
    } else {
      out.push_back(static_cast<char>(ch));
    }
  }
  out = TrimAsciiWhitespace(out);
  if (out.empty() || out == "." || out == "..") {
    return "download_" + std::to_string(now_ms) + ".bin";
  }
  return out;
}

std::string DownloadFileHelper::InferFileNameFromUrl(const std::string& url,
                                                     int64_t now_ms) {
  const auto qpos = url.find('?');
  const std::string clean =
      (qpos == std::string::npos) ? url : url.substr(0, qpos);
  const auto slash = clean.find_last_of('/');
  if (slash != std::string::npos && slash + 1 < clean.size()) {
    const std::string segment = clean.substr(slash + 1);
    if (!segment.empty() && segment != "." && segment != "..") {
      return SanitizeFileName(segment, now_ms);
    }
  }
  return "download_" + std::to_string(now_ms) + ".bin";
}

fs::path DownloadFileHelper::SafeChildPath(const fs::path& dir,
                                           const std::string& file_name,
                                           int64_t now_ms) {
  const fs::path base = dir.lexically_normal();
  const fs::path candidate = (base / file_name).lexically_normal();
  const std::string base_str = base.string();
  const std::string cand_str = candidate.string();
  const std::string prefix =
      (!base_str.empty() && base_str.back() == '/') ? base_str
                                                    : (base_str + "/");
  if (cand_str.size() > prefix.size() && cand_str.rfind(prefix, 0) == 0) {
    return candidate;
  }
  return (base / ("download_" + std::to_string(now_ms) + ".bin"))
      .lexically_normal();
}

fs::path DownloadFileHelper::ResolveDestinationPath(
    const fs::path& dir,
    const std::string& file_name,
    const std::string& conflict_resolution,
    const std::set<std::string>& reserved_paths,
    int64_t now_ms) {
  const std::string safe_name = SanitizeFileName(file_name, now_ms);
  const fs::path initial = SafeChildPath(dir, safe_name, now_ms);
  if (conflict_resolution != "uniqueName") {
    return initial;
  }
  if (!HasPathConflict(initial, reserved_paths)) {
    return initial;
  }
  const fs::path stem = initial.stem();
  const fs::path ext = initial.extension();
  int counter = 1;
  while (true) {
    const std::string candidate_name =
        stem.string() + " (" + std::to_string(counter) + ")" + ext.string();
    const fs::path candidate = SafeChildPath(dir, candidate_name, now_ms);
    if (!HasPathConflict(candidate, reserved_paths)) {
      return candidate;
    }
    ++counter;
  }
}

std::string DownloadFileHelper::SelectIfRangeValidator(
    const std::string& etag,
    const std::string& last_modified) {
  const std::string trimmed_etag = TrimAsciiWhitespace(etag);
  if (!trimmed_etag.empty()) {
    const bool is_weak =
        trimmed_etag.size() >= 2 &&
        (trimmed_etag[0] == 'W' || trimmed_etag[0] == 'w') &&
        trimmed_etag[1] == '/';
    if (!is_weak) {
      return trimmed_etag;
    }
  }
  const std::string trimmed_lm = TrimAsciiWhitespace(last_modified);
  if (!trimmed_lm.empty()) {
    return trimmed_lm;
  }
  return "";
}

bool DownloadFileHelper::TryParseInt64(const std::string& text, int64_t* out) {
  if (!out) return false;
  const std::string trimmed = TrimAsciiWhitespace(text);
  if (trimmed.empty()) return false;
  int64_t val = 0;
  const char* begin = trimmed.data();
  const char* end = trimmed.data() + trimmed.size();
  const auto res = std::from_chars(begin, end, val);
  if (res.ec != std::errc{} || res.ptr != end) {
    return false;
  }
  *out = val;
  return true;
}

bool DownloadFileHelper::TryParseInt(const std::string& text, int* out) {
  if (!out) return false;
  const std::string trimmed = TrimAsciiWhitespace(text);
  if (trimmed.empty()) return false;
  int val = 0;
  const char* begin = trimmed.data();
  const char* end = trimmed.data() + trimmed.size();
  const auto res = std::from_chars(begin, end, val);
  if (res.ec != std::errc{} || res.ptr != end) {
    return false;
  }
  *out = val;
  return true;
}

}  // namespace xue_hua_linux_downloader
