#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "http/winhttp_async_request.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <chrono>
#include <utility>
#include <vector>

#include "storage/download_file_helper.h"

namespace xue_hua_navite_background_downloader {

namespace {

std::wstring Utf8ToWideLocal(const std::string& str) {
  if (str.empty()) return std::wstring();
  int size_needed = MultiByteToWideChar(
      CP_UTF8, 0, str.data(), static_cast<int>(str.size()), nullptr, 0);
  if (size_needed <= 0) return std::wstring();
  std::wstring result(size_needed, 0);
  MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()),
                      &result[0], size_needed);
  return result;
}

std::string WideToUtf8Local(const std::wstring& wstr) {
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

bool HasCrLf(const std::string& s) {
  return s.find('\r') != std::string::npos || s.find('\n') != std::string::npos;
}

std::vector<std::pair<std::string, std::string>> MergeSanitizedHeaders(
    const std::map<std::string, std::string>& base_headers,
    const std::map<std::string, std::string>& extra_headers) {
  std::map<std::string, std::pair<std::string, std::string>> merged;
  auto ingest = [&](const std::map<std::string, std::string>& src) {
    for (const auto& kv : src) {
      if (kv.first.empty() || HasCrLf(kv.first) || HasCrLf(kv.second)) {
        continue;
      }
      const std::string lower = DownloadFileHelper::ToLowerAscii(kv.first);
      if (lower == "user-agent" || lower == "accept-encoding") {
        continue;
      }
      merged[lower] = std::make_pair(kv.first, kv.second);
    }
  };
  ingest(base_headers);
  ingest(extra_headers);
  std::vector<std::pair<std::string, std::string>> out;
  out.reserve(merged.size());
  for (const auto& entry : merged) {
    out.push_back(entry.second);
  }
  return out;
}

}  // namespace

WinHttpAsyncRequest::WinHttpAsyncRequest(
    const std::shared_ptr<WorkerControl>& control,
    const std::atomic<bool>& shutting_down,
    const std::atomic<bool>* abort_flag)
    : control_(control),
      shutting_down_(shutting_down),
      abort_flag_(abort_flag) {
  op_event_ = static_cast<void*>(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
  closing_event_ =
      static_cast<void*>(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
}

WinHttpAsyncRequest::~WinHttpAsyncRequest() {
  Close();
  if (op_event_ != nullptr) {
    ::CloseHandle(static_cast<HANDLE>(op_event_));
    op_event_ = nullptr;
  }
  if (closing_event_ != nullptr) {
    ::CloseHandle(static_cast<HANDLE>(closing_event_));
    closing_event_ = nullptr;
  }
}

void CALLBACK WinHttpAsyncRequest::StatusCallback(
    void* /*h_internet*/,
    uintptr_t context,
    unsigned long status,
    void* status_info,
    unsigned long status_info_len) {
  if (context == 0) return;
  auto* self = reinterpret_cast<WinHttpAsyncRequest*>(context);
  self->OnStatus(status, status_info, status_info_len);
}

void WinHttpAsyncRequest::OnStatus(unsigned long status,
                                   void* /*status_info*/,
                                   unsigned long status_info_len) {
  switch (status) {
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
      if (op_event_ != nullptr) {
        ::SetEvent(static_cast<HANDLE>(op_event_));
      }
      break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
      last_read_bytes_.store(static_cast<uint32_t>(status_info_len));
      if (op_event_ != nullptr) {
        ::SetEvent(static_cast<HANDLE>(op_event_));
      }
      break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
      op_failed_.store(true);
      if (op_event_ != nullptr) {
        ::SetEvent(static_cast<HANDLE>(op_event_));
      }
      break;
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
      if (closing_event_ != nullptr) {
        ::SetEvent(static_cast<HANDLE>(closing_event_));
      }
      break;
    default:
      break;
  }
}

bool WinHttpAsyncRequest::WaitForEvent(int timeout_ms) {
  if (op_event_ == nullptr) return false;
  const int effective_timeout = (std::max)(1000, timeout_ms);
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(effective_timeout);

  HANDLE handles[2] = {static_cast<HANDLE>(op_event_), nullptr};
  DWORD handle_count = 1;
  if (control_ && control_->GetCancelEvent() != nullptr) {
    handles[1] = static_cast<HANDLE>(control_->GetCancelEvent());
    handle_count = 2;
  }

  while (true) {
    if ((control_ && control_->stopped.load()) || shutting_down_.load() ||
        (abort_flag_ && abort_flag_->load())) {
      return false;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      return false;
    }
    const auto remaining_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now)
            .count();
    const DWORD slice = static_cast<DWORD>((std::min<int64_t>)(50, remaining_ms));
    const DWORD wait_res =
        ::WaitForMultipleObjects(handle_count, handles, FALSE, slice);
    if (wait_res == WAIT_OBJECT_0) {
      return !op_failed_.load() && !(control_ && control_->stopped.load()) &&
             !shutting_down_.load() && !(abort_flag_ && abort_flag_->load());
    }
    if (wait_res == WAIT_OBJECT_0 + 1) {
      return false;
    }
    if (wait_res != WAIT_TIMEOUT) {
      return false;
    }
  }
}

bool WinHttpAsyncRequest::OpenSendAndReceive(
    void* h_connect,
    const std::string& verb,
    const std::wstring& url_path,
    bool is_https,
    int max_redirects,
    int connect_timeout_ms,
    int read_timeout_ms,
    const std::map<std::string, std::string>& base_headers,
    const std::map<std::string, std::string>& extra_headers,
    const std::string& body) {
  Close();
  if (!h_connect || !op_event_ || !closing_event_) return false;
  if ((control_ && control_->stopped.load()) || shutting_down_.load() ||
      (abort_flag_ && abort_flag_->load())) {
    return false;
  }

  DWORD flags = is_https ? WINHTTP_FLAG_SECURE : 0;
  HINTERNET h_req = WinHttpOpenRequest(
      static_cast<HINTERNET>(h_connect), Utf8ToWideLocal(verb).c_str(),
      url_path.c_str(), nullptr, WINHTTP_NO_REFERER,
      WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
  if (!h_req) return false;

  if (max_redirects == 0) {
    DWORD opt = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(h_req, WINHTTP_OPTION_REDIRECT_POLICY, &opt, sizeof(opt));
  } else {
    DWORD max_r = static_cast<DWORD>(max_redirects);
    WinHttpSetOption(h_req, WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &max_r,
                     sizeof(max_r));
  }

  const auto sanitized_headers =
      MergeSanitizedHeaders(base_headers, extra_headers);
  for (const auto& kv : sanitized_headers) {
    std::wstring line = Utf8ToWideLocal(kv.first + ": " + kv.second);
    WinHttpAddRequestHeaders(
        h_req, line.c_str(), static_cast<DWORD>(-1L),
        WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
  }
  WinHttpAddRequestHeaders(
      h_req, L"Accept-Encoding: identity", static_cast<DWORD>(-1L),
      WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

  ::ResetEvent(static_cast<HANDLE>(closing_event_));
  ::ResetEvent(static_cast<HANDLE>(op_event_));
  op_failed_.store(false);
  callback_installed_.store(false);

  DWORD_PTR ctx = reinterpret_cast<DWORD_PTR>(this);
  WinHttpSetOption(h_req, WINHTTP_OPTION_CONTEXT_VALUE, &ctx, sizeof(ctx));

  WINHTTP_STATUS_CALLBACK prev_cb = WinHttpSetStatusCallback(
      h_req,
      reinterpret_cast<WINHTTP_STATUS_CALLBACK>(
          &WinHttpAsyncRequest::StatusCallback),
      WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0);
  if (prev_cb == WINHTTP_INVALID_STATUS_CALLBACK) {
    WinHttpCloseHandle(h_req);
    return false;
  }
  callback_installed_.store(true);

  if (control_ && !control_->AttachRequest(h_req)) {
    WinHttpCloseHandle(h_req);
    ::WaitForSingleObject(static_cast<HANDLE>(closing_event_), 2000);
    callback_installed_.store(false);
    return false;
  }
  request_handle_ = h_req;
  request_body_ = body;

  const DWORD body_len = static_cast<DWORD>(request_body_.size());
  BOOL sent = WinHttpSendRequest(
      h_req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
      request_body_.empty() ? WINHTTP_NO_REQUEST_DATA
                            : const_cast<char*>(request_body_.data()),
      body_len, body_len, reinterpret_cast<DWORD_PTR>(this));
  if (!sent && GetLastError() != ERROR_IO_PENDING) {
    Close();
    return false;
  }
  if (!WaitForEvent(connect_timeout_ms + read_timeout_ms)) {
    Close();
    return false;
  }

  ::ResetEvent(static_cast<HANDLE>(op_event_));
  op_failed_.store(false);
  BOOL recv_ok = WinHttpReceiveResponse(h_req, nullptr);
  if (!recv_ok && GetLastError() != ERROR_IO_PENDING) {
    Close();
    return false;
  }
  if (!WaitForEvent(read_timeout_ms)) {
    Close();
    return false;
  }
  return true;
}

int WinHttpAsyncRequest::QueryStatusCode() const {
  if (!request_handle_) return 0;
  DWORD status = 0;
  DWORD sz = sizeof(status);
  if (!WinHttpQueryHeaders(
          static_cast<HINTERNET>(request_handle_),
          WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
          WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz,
          WINHTTP_NO_HEADER_INDEX)) {
    return 0;
  }
  return static_cast<int>(status);
}

int64_t WinHttpAsyncRequest::QueryContentLength() const {
  if (!request_handle_) return -1;
  wchar_t cl_buf[64] = {0};
  DWORD cl_len = sizeof(cl_buf);
  if (!WinHttpQueryHeaders(static_cast<HINTERNET>(request_handle_),
                           WINHTTP_QUERY_CONTENT_LENGTH,
                           WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_len,
                           WINHTTP_NO_HEADER_INDEX)) {
    return -1;
  }
  std::string utf8 = WideToUtf8Local(cl_buf);
  int64_t parsed = -1;
  return DownloadFileHelper::TryParseInt64(utf8, &parsed) ? parsed : -1;
}

std::string WinHttpAsyncRequest::QueryHeader(const wchar_t* name) const {
  if (!request_handle_ || !name) return "";
  DWORD size = 0;
  WinHttpQueryHeaders(static_cast<HINTERNET>(request_handle_),
                      WINHTTP_QUERY_CUSTOM, name, nullptr, &size,
                      WINHTTP_NO_HEADER_INDEX);
  if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) {
    return "";
  }
  std::wstring buf(size / sizeof(wchar_t), L'\0');
  if (!WinHttpQueryHeaders(static_cast<HINTERNET>(request_handle_),
                           WINHTTP_QUERY_CUSTOM, name, &buf[0], &size,
                           WINHTTP_NO_HEADER_INDEX)) {
    return "";
  }
  while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
  return WideToUtf8Local(buf);
}

bool WinHttpAsyncRequest::ReadChunk(char* buffer,
                                    uint32_t max_bytes,
                                    uint32_t* out_bytes_read,
                                    int read_timeout_ms) {
  if (out_bytes_read) *out_bytes_read = 0;
  if (!request_handle_ || !buffer || max_bytes == 0) return false;
  if ((control_ && control_->stopped.load()) || shutting_down_.load() ||
      (abort_flag_ && abort_flag_->load())) {
    return false;
  }

  ::ResetEvent(static_cast<HANDLE>(op_event_));
  op_failed_.store(false);
  last_read_bytes_.store(0);
  BOOL ok = WinHttpReadData(static_cast<HINTERNET>(request_handle_), buffer,
                            static_cast<DWORD>(max_bytes), nullptr);
  if (!ok && GetLastError() != ERROR_IO_PENDING) {
    return false;
  }
  if (!WaitForEvent(read_timeout_ms)) {
    return false;
  }
  if (out_bytes_read) {
    *out_bytes_read = last_read_bytes_.load();
  }
  return true;
}

void WinHttpAsyncRequest::Close() {
  void* handle = request_handle_;
  request_handle_ = nullptr;
  if (handle != nullptr) {
    if (control_) {
      control_->DetachAndCloseRequest(handle);
    } else {
      WinHttpCloseHandle(static_cast<HINTERNET>(handle));
    }
    if (callback_installed_.load() && closing_event_ != nullptr) {
      ::WaitForSingleObject(static_cast<HANDLE>(closing_event_), 5000);
      callback_installed_.store(false);
    }
  }
}

}  // namespace xue_hua_navite_background_downloader
