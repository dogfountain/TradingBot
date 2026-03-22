#include "probability_cache.hpp"

#include <ctime>

ProbabilityCache::ProbabilityCache(int ttl_seconds)
    : ttl_seconds_(ttl_seconds) {}

std::optional<double> ProbabilityCache::get(
    const std::string& market_id) const {
  auto it = store_.find(market_id);
  if (it == store_.end()) return std::nullopt;
  if (std::time(nullptr) - it->second.fetched_at >
      static_cast<std::time_t>(ttl_seconds_))
    return std::nullopt;
  return it->second.p;
}

void ProbabilityCache::set(const std::string& market_id, double p) {
  store_[market_id] = {p, std::time(nullptr)};
}
