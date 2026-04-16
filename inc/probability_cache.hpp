#pragma once

#include <ctime>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

struct CachedProbability {
  double p = 0.0;
  std::time_t fetched_at = 0;
};

/**
 * Thread-safe LLM probability cache with TTL eviction.
 *
 * Invariants:
 * - Only `p` values in the open interval (0, 1) are stored. Anything NaN,
 *   infinite, or outside that range is silently ignored — we never want a
 *   rogue cached value to feed the strategy.
 * - `purge_expired()` is intended to be called once per poll so the map
 *   doesn't grow unbounded as markets come and go. `get()` also respects
 *   TTL so expired entries never leak out between purges.
 */
class ProbabilityCache {
 public:
  explicit ProbabilityCache(int ttl_seconds = 300);

  std::optional<double> get(const std::string& market_id) const;
  /** Returns true if the value was accepted (finite, in (0,1)). */
  bool set(const std::string& market_id, double p);
  void purge_expired();
  std::size_t size() const;

 private:
  int ttl_seconds_;
  mutable std::mutex mu_;
  std::unordered_map<std::string, CachedProbability> store_;
};
