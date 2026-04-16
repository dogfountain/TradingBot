#include "util/warn_once.hpp"

#include <iostream>
#include <mutex>
#include <string>
#include <unordered_set>

namespace bot::util {

namespace {

std::mutex g_mu;
std::unordered_set<std::string> g_seen;

}  // namespace

void warn_once(std::string_view category, std::string_view msg,
               std::string_view key) {
  std::string k;
  k.reserve(category.size() + 1 + key.size());
  k.append(category);
  k.push_back('\0');
  k.append(key.empty() ? category : key);

  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_seen.insert(std::move(k)).second) return;
  }
  std::cerr << '[' << category << "] " << msg << '\n';
}

void reset_warn_once_state_for_testing() {
  std::lock_guard<std::mutex> lk(g_mu);
  g_seen.clear();
}

}  // namespace bot::util
