#pragma once

#include "types.hpp"

#include <ctime>
#include <string>
#include <unordered_set>

struct RiskConfig {
  double initial_bankroll_usd = 10000.0;
  double max_exposure_per_market_usd = 500.0;
  double max_daily_loss_usd = 200.0;
  int max_daily_trades = 20;
};

class RiskEngine {
 public:
  explicit RiskEngine(const RiskConfig& config);

  bool can_execute(const std::string& market_id, const Decision& decision);
  void record_trade(const std::string& market_id, const Decision& decision,
                    double pnl);
  void close_position(const std::string& market_id);
  double get_bankroll() const { return current_bankroll_; }
  double get_loss_today_usd() const { return loss_today_usd_; }

 private:
  void maybe_reset_daily_counters();

  RiskConfig config_;
  double current_bankroll_;
  std::time_t today_start_;
  int trades_today_ = 0;
  double loss_today_usd_ = 0.0;
  std::unordered_set<std::string> open_positions_;
};
