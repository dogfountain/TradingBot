#include "util/process_lock.hpp"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <iostream>

namespace bot::util {

ProcessLock::ProcessLock(std::string lock_path) : path_(std::move(lock_path)) {
  if (path_.empty()) return;
  const int fd = ::open(path_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
  if (fd < 0) {
    std::cerr << "[process_lock] open(" << path_
              << "): " << std::strerror(errno) << '\n';
    return;
  }
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
    if (errno == EWOULDBLOCK) {
      std::cerr << "[process_lock] another process holds " << path_
                << "; continuing without the writer lock (outcome tracker "
                   "state may be shared).\n";
    } else {
      std::cerr << "[process_lock] flock(" << path_
                << "): " << std::strerror(errno) << '\n';
    }
    ::close(fd);
    return;
  }
  fd_ = fd;
}

ProcessLock::~ProcessLock() {
  if (fd_ >= 0) {
    ::flock(fd_, LOCK_UN);
    ::close(fd_);
  }
}

}  // namespace bot::util
