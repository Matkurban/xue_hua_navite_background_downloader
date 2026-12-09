#include "concurrency/connection_permit_pool.h"

#include <algorithm>
#include <chrono>

namespace xue_hua_linux_downloader {

ConnectionPermitPool::ConnectionPermitPool(int initial_max)
    : max_permits_(std::clamp(initial_max, 1, 64)) {}

void ConnectionPermitPool::UpdateMaxPermits(int new_max) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    max_permits_ = std::clamp(new_max, 1, 64);
  }
  cv_.notify_all();
}

bool ConnectionPermitPool::Acquire(const std::atomic<bool>& stop_flag,
                                   const std::atomic<bool>& shutting_down,
                                   const std::atomic<bool>* abort_flag) {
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

void ConnectionPermitPool::Release() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (in_use_ > 0) --in_use_;
  }
  cv_.notify_all();
}

}  // namespace xue_hua_linux_downloader
