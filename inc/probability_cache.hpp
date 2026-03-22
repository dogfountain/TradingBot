#pragma once

#include <ctime>
#include <optional>
#include <string>
#include <unordered_map>

struct CachedProbability {
  double p = 0.0;
  std::time_t fetched_at = 0;
};

class ProbabilityCache {
 public:
  explicit ProbabilityCache(int ttl_seconds = 300);

  std::optional<double> get(const std::string& market_id) const;
  void set(const std::string& market_id, double p);

 private:
  int ttl_seconds_;
  std::unordered_map<std::string, CachedProbability> store_;
};
