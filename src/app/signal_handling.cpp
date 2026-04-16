#include "app/signal_handling.hpp"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace bot::app {

namespace {

std::atomic<bool>* g_should_run = nullptr;
int g_pipe_read = -1;
int g_pipe_write = -1;

#ifndef _WIN32
void handler(int sig) {
  (void)sig;
  if (g_should_run) g_should_run->store(false, std::memory_order_relaxed);
  if (g_pipe_write >= 0) {
    const char b = 1;
    // Ignore EINTR/EAGAIN; the atomic store above is the source of truth and
    // the pipe is just a wakeup hint for select(2)-style loops.
    while (::write(g_pipe_write, &b, 1) == -1 && errno == EINTR) {
    }
  }
}
#endif

}  // namespace

void install_shutdown_handlers(std::atomic<bool>& should_run) {
  g_should_run = &should_run;
#ifndef _WIN32
  if (g_pipe_read < 0) {
    int fds[2] = {-1, -1};
    if (::pipe(fds) == 0) {
      for (int fd : fds) {
        int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags != -1) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int fdflags = ::fcntl(fd, F_GETFD, 0);
        if (fdflags != -1) ::fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC);
      }
      g_pipe_read = fds[0];
      g_pipe_write = fds[1];
    }
  }

  struct sigaction sa{};
  sa.sa_handler = handler;
  sigemptyset(&sa.sa_mask);
  // Don't use SA_RESTART: let the handler interrupt a blocked read so the
  // main loop notices shutdown quickly.
  sa.sa_flags = 0;
  sigaction(SIGINT, &sa, nullptr);
  sigaction(SIGTERM, &sa, nullptr);

  struct sigaction ign{};
  ign.sa_handler = SIG_IGN;
  sigemptyset(&ign.sa_mask);
  sigaction(SIGPIPE, &ign, nullptr);
#else
  std::signal(SIGINT, [](int) {
    if (g_should_run) g_should_run->store(false, std::memory_order_relaxed);
  });
  std::signal(SIGTERM, [](int) {
    if (g_should_run) g_should_run->store(false, std::memory_order_relaxed);
  });
#endif
}

int shutdown_pipe_read_fd() { return g_pipe_read; }

}  // namespace bot::app
