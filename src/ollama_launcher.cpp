#include "ollama_launcher.hpp"

#include "curl_http_client.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <thread>

#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <vector>
#include <windows.h>
#endif

namespace {

std::optional<std::string> ollama_origin_for_auto_start(
    const std::string& url) {
  const char* http = "http://";
  const char* https = "https://";
  if (url.rfind(http, 0) != 0 && url.rfind(https, 0) != 0) return std::nullopt;
  std::size_t start = url.find("://");
  if (start == std::string::npos) return std::nullopt;
  start += 3;
  std::size_t slash = url.find('/', start);
  std::string authority =
      slash == std::string::npos ? url.substr(start)
                                 : url.substr(start, slash - start);
  if (authority != "127.0.0.1:11434" && authority != "localhost:11434")
    return std::nullopt;
  const bool tls = url.rfind(https, 0) == 0;
  return std::string(tls ? "https://" : "http://") + authority;
}

bool tags_endpoint_ok(CurlHttpClient& http, const std::string& origin) {
  try {
    (void)http.get(origin + "/api/tags", {});
    return true;
  } catch (...) {
    return false;
  }
}

#ifndef _WIN32

// Resolve a command to an absolute path using our own PATH traversal so we
// can use execv (not execlp). Rejects relative paths that contain slashes
// unless they resolve to an existing regular file with exec bits. This
// defends against a malicious entry on PATH silently shadowing the real
// ollama binary.
std::optional<std::string> resolve_executable(const std::string& name) {
  namespace fs = std::filesystem;
  // Caller-provided absolute path via env.
  const char* override_path = std::getenv("OLLAMA_BIN");
  if (override_path && override_path[0]) {
    fs::path p(override_path);
    if (p.is_absolute() && fs::is_regular_file(p) &&
        ::access(override_path, X_OK) == 0) {
      return std::string(override_path);
    }
    std::cerr << "[ollama] OLLAMA_BIN is not an executable absolute path: "
              << override_path << "\n";
    return std::nullopt;
  }
  if (name.find('/') != std::string::npos) return std::nullopt;
  const char* path_env = std::getenv("PATH");
  if (!path_env || !path_env[0]) return std::nullopt;
  std::string p(path_env);
  std::size_t i = 0;
  while (i < p.size()) {
    std::size_t j = p.find(':', i);
    const std::string dir =
        p.substr(i, j == std::string::npos ? std::string::npos : j - i);
    if (!dir.empty() && dir[0] == '/') {  // skip relative PATH entries
      const fs::path cand = fs::path(dir) / name;
      if (fs::is_regular_file(cand) && ::access(cand.c_str(), X_OK) == 0)
        return cand.string();
    }
    if (j == std::string::npos) break;
    i = j + 1;
  }
  return std::nullopt;
}

// Double-fork so the orphaned ollama process is reaped by init and the
// calling process doesn't have to install a process-wide SIGCHLD handler.
bool spawn_ollama_serve() {
  const auto resolved = resolve_executable("ollama");
  if (!resolved.has_value()) {
    std::cerr << "[ollama] cannot find `ollama` on PATH. Install from "
                 "https://ollama.com or set OLLAMA_BIN=/absolute/path.\n";
    return false;
  }

  pid_t pid = fork();
  if (pid < 0) return false;
  if (pid == 0) {
    // First child: detach into its own session, fork again, then exit so
    // the grandchild is inherited by init and reaped automatically.
    setsid();
    pid_t gc = fork();
    if (gc < 0) _exit(127);
    if (gc != 0) _exit(0);  // first child exits, grandchild continues
    int fd = open("/dev/null", O_RDWR);
    if (fd >= 0) {
      dup2(fd, STDIN_FILENO);
      dup2(fd, STDOUT_FILENO);
      dup2(fd, STDERR_FILENO);
      if (fd > 2) close(fd);
    }
    char* argv[] = {const_cast<char*>(resolved->c_str()),
                    const_cast<char*>("serve"), nullptr};
    execv(resolved->c_str(), argv);
    // If execv fails the grandchild exits with a distinctive code so a
    // parent using waitpid would see it; init still reaps either way.
    _exit(127);
  }
  // Parent reaps the first child (which exited immediately) so it doesn't
  // leave a zombie here either.
  int status = 0;
  waitpid(pid, &status, 0);
  return true;
}

#else

bool spawn_ollama_serve() {
  STARTUPINFOA si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  std::string cmd = "ollama serve";
  std::vector<char> buf(cmd.begin(), cmd.end());
  buf.push_back('\0');
  if (!CreateProcessA(nullptr, buf.data(), nullptr, nullptr, FALSE,
                      CREATE_NEW_PROCESS_GROUP | DETACHED_PROCESS |
                          CREATE_NO_WINDOW,
                      nullptr, nullptr, &si, &pi)) {
    return false;
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
}

#endif

}  // namespace

void ensure_local_ollama_running(const std::string& local_llm_url) {
  const char* v = std::getenv("LOCAL_LLM_AUTO_START_OLLAMA");
  if (v && v[0] &&
      (v[0] == '0' || v[0] == 'f' || v[0] == 'F' || v[0] == 'n' ||
       v[0] == 'N'))
    return;

  std::optional<std::string> origin =
      ollama_origin_for_auto_start(local_llm_url);
  if (!origin.has_value()) return;

  CurlHttpClient http;
  if (tags_endpoint_ok(http, *origin)) return;

  std::cerr << "Ollama not reachable at " << *origin
            << "; starting `ollama serve` in the background...\n";

#ifndef _WIN32
  // Prevent racing auto-starts (e.g. two bot processes started close together).
  // A TTL-based sidecar lets us skip spawn if another process announced one in
  // the last minute; on crash the stale file is ignored after the TTL expires.
  namespace fs = std::filesystem;
  fs::path lock_path;
  if (const char* home = std::getenv("HOME"); home && home[0]) {
    lock_path = fs::path(home) / ".cache" / "tradingbot" / "ollama.lock";
    std::error_code ec;
    fs::create_directories(lock_path.parent_path(), ec);
  }
  if (!lock_path.empty()) {
    std::error_code ec;
    const auto now = std::chrono::system_clock::now();
    if (fs::exists(lock_path, ec)) {
      const auto last_write = fs::last_write_time(lock_path, ec);
      if (!ec) {
        const auto age =
            std::chrono::duration_cast<std::chrono::seconds>(
                decltype(last_write)::clock::now() - last_write)
                .count();
        if (age >= 0 && age < 60) {
          std::cerr << "[ollama] another process appears to be starting "
                       "`ollama serve` (lock age "
                    << age << "s); waiting instead of respawning.\n";
          for (int waited = 0; waited < 30000; waited += 500) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            if (tags_endpoint_ok(http, *origin)) return;
          }
          return;
        }
      }
    }
    (void)now;
    std::ofstream(lock_path).put('\n');
  }
#endif

  if (!spawn_ollama_serve()) {
    std::cerr << "Failed to spawn `ollama serve`. Install Ollama from "
                 "https://ollama.com or start it manually.\n";
    return;
  }

  const int max_ms = 30000;
  const int step_ms = 250;
  for (int waited = 0; waited < max_ms; waited += step_ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(step_ms));
    if (tags_endpoint_ok(http, *origin)) {
      std::cerr << "Ollama is ready.\n";
      return;
    }
  }
  std::cerr << "Ollama did not become ready within " << (max_ms / 1000)
            << "s. Check `ollama serve` or run: ollama pull <model>\n";
}
