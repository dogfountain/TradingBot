#pragma once

#include "strategy.hpp"
#include "types.hpp"

#include <fstream>
#include <mutex>
#include <string>

class CsvLogger {
 public:
  explicit CsvLogger(std::string path);

  /** ttl_sec = seconds from signal time to market end (expires_at); -1 if unknown. */
  void log(const MarketSnapshot& market, double price, double p,
           bool cache_hit, bool filter_passed, const Decision& decision,
           double bankroll, double loss_today, const StrategyConfig& strat,
           double ttl_sec);

 private:
  std::mutex mu_;
  std::ofstream out_;
};
