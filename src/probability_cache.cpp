#include "probability_cache.hpp"

#include <cmath>
#include <ctime>

ProbabilityCache::ProbabilityCache(int ttl_seconds)
    : ttl_seconds_(ttl_seconds > 0 ? ttl_seconds : 1) {}

std::optional<double> ProbabilityCache::get(
    const std::string& market_id) const {
  std::lock_guard<std::mutex> lk(mu_);
  auto it = store_.find(market_id);
  if (it == store_.end()) return std::nullopt;
  if (std::time(nullptr) - it->second.fetched_at >
      static_cast<std::time_t>(ttl_seconds_))
    return std::nullopt;
  return it->second.p;
}

bool ProbabilityCache::set(const std::string& market_id, double p) {
  if (!std::isfinite(p) || p <= 0.0 || p >= 1.0) return false;
  std::lock_guard<std::mutex> lk(mu_);
  store_[market_id] = {p, std::time(nullptr)};
  return true;
}

void ProbabilityCache::purge_expired() {
  const std::time_t now = std::time(nullptr);
  const std::time_t ttl = static_cast<std::time_t>(ttl_seconds_);
  std::lock_guard<std::mutex> lk(mu_);
  for (auto it = store_.begin(); it != store_.end();) {
    if (now - it->second.fetched_at > ttl)
      it = store_.erase(it);
    else
      ++it;
  }
}

std::size_t ProbabilityCache::size() const {
  std::lock_guard<std::mutex> lk(mu_);
  return store_.size();
}
