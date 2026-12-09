#include "concurrency/bandwidth_limiter.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace xue_hua_linux_downloader {

namespace {

int64_t MonotonicNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

}  // namespace

BandwidthLimiter::BandwidthLimiter(int64_t bytes_per_sec)
    : bytes_per_sec_(std::max<int64_t>(0, bytes_per_sec)),
      available_tokens_(
          static_cast<double>(std::max<int64_t>(0, bytes_per_sec))),
      last_refill_ms_(MonotonicNowMs()) {}

void BandwidthLimiter::UpdateRate(int64_t new_rate) {
  std::lock_guard<std::mutex> lock(mu_);
  const int64_t clamped = std::max<int64_t>(0, new_rate);
  bytes_per_sec_.store(clamped);
  available_tokens_ = static_cast<double>(clamped);
  last_refill_ms_ = MonotonicNowMs();
}

void BandwidthLimiter::Consume(int64_t bytes,
                               const std::atomic<bool>& stop_flag,
                               const std::atomic<bool>& shutting_down,
                               const std::atomic<bool>* abort_flag) {
  const int64_t rate = bytes_per_sec_.load();
  if (rate <= 0 || bytes <= 0) return;
  int64_t sleep_ms = 0;
  {
    std::lock_guard<std::mutex> lock(mu_);
    const int64_t now = MonotonicNowMs();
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

void BandwidthLimiter::SleepInterruptibly(
    int64_t total_ms,
    const std::atomic<bool>& stop_flag,
    const std::atomic<bool>& shutting_down,
    const std::atomic<bool>* abort_flag) {
  int64_t remaining = total_ms;
  while (remaining > 0) {
    if (stop_flag.load() || shutting_down.load() ||
        (abort_flag && abort_flag->load())) {
      return;
    }
    const int64_t step = std::min<int64_t>(20, remaining);
    std::this_thread::sleep_for(std::chrono::milliseconds(step));
    remaining -= step;
  }
}

}  // namespace xue_hua_linux_downloader
