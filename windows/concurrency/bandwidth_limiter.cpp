#include "concurrency/bandwidth_limiter.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace xue_hua_navite_background_downloader {

namespace {

int64_t CurrentEpochMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch())
      .count();
}

void SleepInterruptibly(int64_t delay_ms,
                        const std::atomic<bool>& stop1,
                        const std::atomic<bool>& stop2,
                        const std::atomic<bool>* stop3) {
  int64_t remaining = delay_ms;
  while (remaining > 0 && !stop1.load() && !stop2.load() &&
         (!stop3 || !stop3->load())) {
    int64_t slice = (std::min<int64_t>)(50, remaining);
    std::this_thread::sleep_for(std::chrono::milliseconds(slice));
    remaining -= slice;
  }
}

}  // namespace

BandwidthLimiter::BandwidthLimiter(int64_t bytes_per_sec)
    : bytes_per_sec_((std::max<int64_t>)(0, bytes_per_sec)),
      available_tokens_(
          static_cast<double>((std::max<int64_t>)(0, bytes_per_sec))),
      last_refill_ms_(CurrentEpochMs()) {}

void BandwidthLimiter::UpdateRate(int64_t new_rate) {
  std::lock_guard<std::mutex> lock(mu_);
  const int64_t clamped = (std::max<int64_t>)(0, new_rate);
  bytes_per_sec_.store(clamped);
  available_tokens_ = static_cast<double>(clamped);
  last_refill_ms_ = CurrentEpochMs();
}

void BandwidthLimiter::Consume(int64_t bytes,
                               const std::shared_ptr<WorkerControl>& control,
                               const std::atomic<bool>& shutting_down,
                               const std::atomic<bool>* abort_flag) {
  const int64_t rate = bytes_per_sec_.load();
  if (rate <= 0 || bytes <= 0) return;
  int64_t sleep_ms = 0;
  {
    std::lock_guard<std::mutex> lock(mu_);
    const int64_t now = CurrentEpochMs();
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

}  // namespace xue_hua_navite_background_downloader
