#pragma once

#include "polymarket_client.hpp"
#include "types.hpp"

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

/** Path for `*.stats.json` next to `BUY_OUTCOME_CSV` (used by TUI + tracker). */
inline std::string outcome_stats_path_from_csv(
    const std::string& buy_outcome_csv_path) {
  constexpr std::string_view suf = ".csv";
  if (buy_outcome_csv_path.size() >= suf.size() &&
      buy_outcome_csv_path.compare(buy_outcome_csv_path.size() - suf.size(),
                                   suf.size(), suf) == 0) {
    return std::string(buy_outcome_csv_path.data(),
                       buy_outcome_csv_path.size() - suf.size()) +
           ".stats.json";
  }
  return buy_outcome_csv_path + ".stats.json";
}

/**
 * Queues BUY signals, polls Gamma after endDate, appends a CSV with win/loss
 * vs outcome index 0 (same side as yes_price / Kelly BUY).
 */
class BuyOutcomeTracker {
 public:
  BuyOutcomeTracker(std::string csv_path, std::string pending_path,
                    int check_after_end_grace_sec, int abandon_after_sec);

  void record_buy(const MarketSnapshot& market, const Decision& decision,
                  double yes_price);

  void poll(const PolymarketClient& pm);

  /**
   * When the gate is on: require rolling win rate over the last
   * `gate_lookback_` resolved outcomes (not all-time) to be >= `gate_min_win_rate_`
   * once there are at least `gate_min_resolved_` samples in that window.
   */
  bool allows_buy() const;

 private:
  struct Pending {
    std::uint64_t signal_id = 0;
    std::string market_id;
    std::string question;
    std::int64_t signal_time = 0;
    std::int64_t expires_at = 0;
    double entry_yes_price = 0.0;
  };

  static std::int64_t effective_expires(const Pending& p);

  void ensure_stats_file();
  void ensure_pending_file();
  void reconcile_stats_from_csv_tail();
  void load_pending();
  void save_pending() const;
  void load_stats();
  void save_stats();

  std::string csv_path_;
  std::string pending_path_;
  std::string stats_path_;
  int grace_after_end_sec_ = 0;
  int abandon_after_sec_ = 864000;
  std::uint64_t next_signal_id_ = 1;
  int wins_ = 0;
  int resolved_total_ = 0;
  std::vector<Pending> pending_;
  mutable std::mutex mu_;

  /** Last N resolved outcomes (1 = win, 0 = loss), newest at back. */
  std::deque<std::uint8_t> recent_resolved_wins_;
  /** When true, can block BUYs from a low rolling win rate (often stops all trades). */
  bool gate_enabled_ = false;
  double gate_min_win_rate_ = 0.55;
  int gate_min_resolved_ = 8;
  int gate_lookback_ = 30;
};
