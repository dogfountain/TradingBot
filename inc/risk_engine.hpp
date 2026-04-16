#pragma once

#include "types.hpp"

#include <cstddef>
#include <ctime>
#include <mutex>
#include <string>
#include <unordered_set>

struct RiskConfig {
  // Must be >= typical STRATEGY_MAX_BET_USD or Kelly-sized BUYs are rejected.
  double max_exposure_per_market_usd = 1000.0;
  // NET daily PnL floor. When `daily_net_pnl_usd` goes below
  // `-max_daily_net_loss_usd`, further BUYs are denied until the next day.
  // Wins offset losses (unlike the pre-Phase-1 model).
  double max_daily_net_loss_usd = 200.0;
  int max_daily_trades = 20;
  // If true, the daily window rolls 24h from construction. Default is UTC
  // midnight alignment, which is how every human will read the daily stats.
  bool rolling_24h = false;
};

class RiskEngine {
 public:
  explicit RiskEngine(const RiskConfig& config);

  // Pre-execution gate. Thread-safe.
  bool can_execute(const std::string& market_id, const Decision& decision);

  // Called right after a BUY is placed. `pnl` is mark-to-market (usually 0 at
  // entry) and is applied signed to the daily net PnL counter.
  void record_trade(const std::string& market_id, const Decision& decision,
                    double pnl);

  // Apply realized settlement PnL when a YES position closes. Signed.
  void record_settlement(const std::string& market_id, double pnl_usd);

  void close_position(const std::string& market_id);

  // Read-only snapshots for TUI / CSV. Thread-safe.
  double get_loss_today_usd() const;          // magnitude of net drawdown (0 if positive)
  double get_daily_net_pnl_usd() const;       // signed
  std::size_t get_open_position_count() const;
  int get_trades_today() const;

  // Constant config accessors so the TUI can render `x / max` without a
  // separate copy of the config struct.
  int get_max_daily_trades() const noexcept { return config_.max_daily_trades; }
  double get_max_daily_net_loss_usd() const noexcept {
    return config_.max_daily_net_loss_usd;
  }
  double get_max_exposure_per_market_usd() const noexcept {
    return config_.max_exposure_per_market_usd;
  }

 private:
  // Must be called with `mu_` held.
  void maybe_reset_daily_counters_locked();

  RiskConfig config_;
  mutable std::mutex mu_;
  std::time_t today_start_ = 0;
  int trades_today_ = 0;
  double daily_net_pnl_usd_ = 0.0;  // signed
  std::unordered_set<std::string> open_positions_;
};
