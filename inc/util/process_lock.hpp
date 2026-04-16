#pragma once

#include <string>

namespace bot::util {

// RAII advisory single-writer lock over a sidecar file using flock(2).
// On construction attempts to acquire an exclusive non-blocking lock. on
// failure `held()` returns false and callers can decide whether to bail out
// or proceed read-only. The file descriptor is closed on destruction, which
// releases the flock.
class ProcessLock {
 public:
  explicit ProcessLock(std::string lock_path);
  ~ProcessLock();

  ProcessLock(const ProcessLock&) = delete;
  ProcessLock& operator=(const ProcessLock&) = delete;

  bool held() const { return fd_ >= 0; }
  const std::string& path() const { return path_; }

 private:
  std::string path_;
  int fd_ = -1;
};

}  // namespace bot::util
