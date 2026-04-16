#pragma once

#include "types.hpp"

#include <cmath>
#include <ctime>
#include <string>
#include <vector>

struct StrategyConfig {
  /** Notional base for fractional Kelly sizing (replaces bankroll). */
  double kelly_base_usd = 10000.0;
  double kelly_fraction = 0.25;
  /** Min EV per $1 staked after fees (e.g. 0.05 = 5% edge; article-style pickiness). */
  double min_ev_threshold = 0.05;
  /**
   * If > 0, require (p - yes_price) >= this so the model is clearly above the
   * market-implied YES prob (reduces marginal “barely positive EV” buys).
   */
  double min_edge = 0.02;
  double min_bet_size_usd = 1.0;
  double max_bet_size_usd = 1000.0;
  double fee_rate = 0.02;
  double max_raw_kelly = 0.50;
};

inline double clamp(double v, double lo, double hi) noexcept {
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

Decision decide(double p, double price, const StrategyConfig& cfg) noexcept;

struct MarketFilter {
  double min_volume_usd = 1000.0;
  /** Min seconds until resolution (default 1h). Use **0** for sub-hour / 5m markets. */
  double min_ttl_seconds = 3600.0;
  /** Max seconds until resolution (e.g. **600** = within 10 minutes). When >0,
   *  the Polymarket Gamma request adds end_date_min/end_date_max (UTC) so short
   *  markets are not missing from the default global sort. Short window (≤24h):
   *  markets without a parsed end time are dropped. 0 = no max / no date window. */
  double max_ttl_seconds = 0.0;
  double min_yes_price = 0.05;
  double max_yes_price = 0.95;
  /** If non-empty, question must contain at least one substring (case-insensitive). */
  std::vector<std::string> question_include_any;
  /** If non-empty, question must not contain any of these substrings. */
  std::vector<std::string> question_exclude_any;
};

bool should_query_llm(const MarketSnapshot& m, const MarketFilter& f,
                      std::time_t now) noexcept;
