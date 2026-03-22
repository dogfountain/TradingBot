#include "ollama_launcher.hpp"

#include "curl_http_client.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>
#include <thread>

#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <vector>
#include <windows.h>
#endif

namespace {

std::optional<std::string> ollama_origin_for_auto_start(const std::string& url) {
  const char* http = "http://";
  const char* https = "https://";
  if (url.rfind(http, 0) != 0 && url.rfind(https, 0) != 0) return std::nullopt;
  std::size_t start = url.find("://");
  if (start == std::string::npos) return std::nullopt;
  start += 3;
  std::size_t slash = url.find('/', start);
  std::string authority =
      slash == std::string::npos ? url.substr(start) : url.substr(start, slash - start);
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

bool spawn_ollama_serve() {
  signal(SIGCHLD, SIG_IGN);
  pid_t pid = fork();
  if (pid < 0) return false;
  if (pid == 0) {
    setsid();
    int fd = open("/dev/null", O_RDWR);
    if (fd >= 0) {
      dup2(fd, STDIN_FILENO);
      dup2(fd, STDOUT_FILENO);
      dup2(fd, STDERR_FILENO);
      if (fd > 2) close(fd);
    }
    execlp("ollama", "ollama", "serve", nullptr);
    _exit(127);
  }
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
                      CREATE_NEW_PROCESS_GROUP | DETACHED_PROCESS | CREATE_NO_WINDOW,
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
  if (v && v[0] && (v[0] == '0' || v[0] == 'f' || v[0] == 'F' || v[0] == 'n' ||
                    v[0] == 'N'))
    return;

  std::optional<std::string> origin = ollama_origin_for_auto_start(local_llm_url);
  if (!origin.has_value()) return;

  CurlHttpClient http;
  if (tags_endpoint_ok(http, *origin)) return;

  std::cerr << "Ollama not reachable at " << *origin
            << "; starting `ollama serve` in the background...\n";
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
