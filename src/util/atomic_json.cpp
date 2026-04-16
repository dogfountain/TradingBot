#include "util/atomic_json.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <system_error>

namespace bot::util {

namespace {

std::string temp_path_for(const std::string& path) {
  static std::mt19937_64 rng{std::random_device{}()};
  const auto nonce = rng();
  std::string out;
  out.reserve(path.size() + 32);
  out.append(path);
  out.append(".tmp.");
  out.append(std::to_string(::getpid()));
  out.append(".");
  out.append(std::to_string(nonce));
  return out;
}

}  // namespace

bool write_json_atomic(const std::string& path, const nlohmann::json& doc,
                       int indent) {
  if (path.empty()) return false;
  const std::string tmp = temp_path_for(path);

  // Write + fsync. Using POSIX primitives rather than ofstream so fsync(2) is
  // accessible. an ofstream::flush() only gets the data into the kernel.
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) {
    std::cerr << "[atomic_json] open(" << tmp
              << "): " << std::strerror(errno) << '\n';
    return false;
  }
  const std::string text = doc.dump(indent);
  std::size_t written = 0;
  while (written < text.size()) {
    const ssize_t n =
        ::write(fd, text.data() + written, text.size() - written);
    if (n < 0) {
      if (errno == EINTR) continue;
      std::cerr << "[atomic_json] write(" << tmp
                << "): " << std::strerror(errno) << '\n';
      ::close(fd);
      ::unlink(tmp.c_str());
      return false;
    }
    written += static_cast<std::size_t>(n);
  }
  if (::fsync(fd) != 0) {
    // fsync can legitimately fail on some filesystems (e.g. tmpfs on macOS).
    // It's not fatal , the rename still gives us atomicity. Log once at debug.
  }
  ::close(fd);

  if (::rename(tmp.c_str(), path.c_str()) != 0) {
    std::cerr << "[atomic_json] rename(" << tmp << " -> " << path
              << "): " << std::strerror(errno) << '\n';
    ::unlink(tmp.c_str());
    return false;
  }
  return true;
}

LoadResult load_json_safe(const std::string& path, nlohmann::json& out) {
  LoadResult r;
  std::ifstream in(path);
  if (!in) {
    r.missing = true;
    return r;
  }
  std::string raw((std::istreambuf_iterator<char>(in)),
                  std::istreambuf_iterator<char>());
  if (raw.empty()) {
    r.ok = true;
    out = nlohmann::json::object();
    return r;
  }
  nlohmann::json j = nlohmann::json::parse(raw, nullptr, /*allow_exceptions=*/false);
  if (j.is_discarded()) {
    r.corrupt = true;
    const auto ts = std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
    std::string side = path + ".corrupt." + std::to_string(ts) + ".json";
    // Copy rather than rename so the live file stays in place for the next
    // caller. if the caller persists a fresh doc we won't have left a gap.
    std::ifstream src(path, std::ios::binary);
    std::ofstream dst(side, std::ios::binary | std::ios::trunc);
    if (src && dst) {
      dst << src.rdbuf();
      r.corrupt_copy_path = std::move(side);
    }
    std::cerr << "[atomic_json] " << path
              << " is corrupt; preserved side-car: "
              << (r.corrupt_copy_path.empty() ? "(copy failed)"
                                              : r.corrupt_copy_path)
              << '\n';
    return r;
  }
  out = std::move(j);
  r.ok = true;
  return r;
}

}  // namespace bot::util
