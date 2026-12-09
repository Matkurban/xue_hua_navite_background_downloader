#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "concurrency/worker_control.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>

namespace xue_hua_navite_background_downloader {

WorkerControl::WorkerControl() {
  cancel_event = static_cast<void*>(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
}

WorkerControl::~WorkerControl() {
  DisconnectAllRequests();
  if (cancel_event != nullptr) {
    ::CloseHandle(static_cast<HANDLE>(cancel_event));
    cancel_event = nullptr;
  }
}

bool WorkerControl::AttachRequest(void* req) {
  std::lock_guard<std::mutex> lock(request_mutex);
  if (stopped.load() || req == nullptr) {
    return false;
  }
  active_requests.push_back(req);
  return true;
}

void WorkerControl::DetachAndCloseRequest(void* req) {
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

void WorkerControl::DisconnectAllRequests() {
  std::vector<void*> to_close;
  {
    std::lock_guard<std::mutex> lock(request_mutex);
    to_close.swap(active_requests);
  }
  for (void* req : to_close) {
    if (req) WinHttpCloseHandle(static_cast<HINTERNET>(req));
  }
}

void WorkerControl::Cancel(bool delete_partial) {
  if (delete_partial) {
    delete_partial_on_exit.store(true);
  }
  stopped.store(true);
  if (cancel_event != nullptr) {
    ::SetEvent(static_cast<HANDLE>(cancel_event));
  }
  DisconnectAllRequests();
}

void* WorkerControl::GetCancelEvent() const {
  return cancel_event;
}

}  // namespace xue_hua_navite_background_downloader
