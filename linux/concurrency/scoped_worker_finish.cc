#include "concurrency/scoped_worker_finish.h"

namespace xue_hua_linux_downloader {

ScopedWorkerFinish::~ScopedWorkerFinish() {
  if (flag) {
    flag->store(true);
  }
}

}  // namespace xue_hua_linux_downloader
