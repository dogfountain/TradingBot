#pragma once

#include "types.hpp"

#include <cmath>
#include <ctime>
#include <string>
#include <vector>

struct StrategyConfig {
  // Notional base for fractional Kelly sizing. Does NOT track real bankroll;
  // tune together with kelly_fraction and max_bet_size_usd.
  double kelly_base_usd = 10000.0;
  double kelly_fraction = 0.25;
  // Minimum EV per $1 staked after fees. Post-Phase-1 this is the canonical
  // unit; the env name stays STRATEGY_MIN_EV for config compatibility.
  double min_ev_threshold = 0.02;
  // If > 0, require (p - yes_price) >= this so the model is clearly above
  // the market-implied YES prob (reduces marginal barely-positive-EV buys).
  double min_edge = 0.02;
  double min_bet_size_usd = 1.0;
  double max_bet_size_usd = 1000.0;
  // Fee charged on BOTH legs (entry and exit). See strategy.cpp for the
  // full formula; an exchange advertising 0.02 roundtrip should split to
  // 0.01 here if its fee applies only once per direction.
  double fee_rate = 0.02;
  double max_raw_kelly = 0.50;
};

// Back-compat clamp helper kept for callers that still use it.
inline double clamp(double v, double lo, double hi) noexcept {
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

// Core decision function.
//
// Per $1 *intended* YES stake at market price `price` (both sides' fees in):
//   pay   (1 + fee)            up front (stake + entry fee)
//   win:  collect (1 - fee)/price  (YES pays $1/share, minus exit fee)
//   lose: collect 0
//
//   net_win_per_dollar  = (1 - fee)/price - (1 + fee)
//   net_loss_per_dollar = -(1 + fee)
//   ev_per_dollar       = p * net_win - (1 - p) * (1 + fee)
//                       = p * (1 - fee)/price - (1 + fee)
//
// Kelly uses b = net_win / |net_loss|;  f* = (p*b - (1-p)) / b.
//
// Returns SKIP with a typed `Reason` on invalid inputs (no silent clamping).
Decision decide(double p, double price, const StrategyConfig& cfg) noexcept;

struct MarketFilter {
  double min_volume_usd = 1000.0;
  // Min seconds until resolution (default 1h). Use 0 for sub-hour markets.
  double min_ttl_seconds = 3600.0;
  // Max seconds until resolution. When > 0, the Gamma request adds
  // end_date_min/max (UTC) so short markets are not missing from the
  // global sort. For a short cap (<= 24h), markets without a parsed end
  // time are dropped.
  double max_ttl_seconds = 0.0;
  double min_yes_price = 0.05;
  double max_yes_price = 0.95;
  std::vector<std::string> question_include_any;
  std::vector<std::string> question_exclude_any;
};

bool should_query_llm(const MarketSnapshot& m, const MarketFilter& f,
                      std::time_t now) noexcept;
