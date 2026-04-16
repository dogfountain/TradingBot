#pragma once

#include "polymarket_client.hpp"
#include "types.hpp"
#include "util/process_lock.hpp"

#include <cstdint>

class RiskEngine;
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

/** Path for `*.stats.json` next to `BUY_OUTCOME_CSV`. */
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

/** Snapshot for TUI (live. no disk read). */
struct OutcomeHudSnapshot {
  int wins = 0;
  int resolved = 0;
  int pending = 0;
  int recent_wins = 0;
  int recent_n = 0;
  // All-time realized PnL across resolved YES positions (USD, signed).
  // Persisted in stats.json. Wins use yes_position_pnl_usd(). losses are -stake.
  double total_pnl_usd = 0.0;
  // Most recent settlement (empty when nothing has resolved yet).
  std::string last_question;
  bool last_won = false;
  double last_pnl_usd = 0.0;
  std::int64_t last_resolved_at = 0;
};

/** Lightweight pending-row snapshot for the TUI. */
struct OutcomePendingRow {
  std::string market_id;
  std::string question;
  std::int64_t signal_time = 0;
  std::int64_t expires_at = 0;
  double entry_yes_price = 0.0;
  double entry_stake_usd = 0.0;
  // Polymarket frontend URL (built at record_buy time). Empty if the API
  // didn't supply a slug.
  std::string url;
};

/**
 * Tracks YES-side BUYs: pending queue until Gamma reports resolution, CSV audit
 * log, JSON stats + rolling window for the win-rate gate, optional LLM memory.
 */
class BuyOutcomeTracker {
 public:
  BuyOutcomeTracker(std::string csv_path, std::string pending_path,
                    int check_after_end_grace_sec, int abandon_after_sec,
                    RiskEngine* risk = nullptr);

  void record_buy(const MarketSnapshot& market, const Decision& decision,
                  double yes_price, std::string llm_thought = {});

  /** Resolution poll (call once per bot iteration, before new signals). */
  void poll(const PolymarketClient& pm);

  bool allows_buy() const;

  OutcomeHudSnapshot hud_snapshot() const;

  /** Up to `max_rows` pending entries, freshest first. Thread-safe. */
  std::vector<OutcomePendingRow> pending_snapshot(std::size_t max_rows) const;

 private:
  struct Pending {
    std::uint64_t signal_id = 0;
    std::string market_id;
    std::string question;
    std::int64_t signal_time = 0;
    std::int64_t expires_at = 0;
    double entry_yes_price = 0.0;
    double entry_stake_usd = 0.0;
    std::string llm_thought;
    // Cached Polymarket frontend URL so we can rebuild the link without
    // re-resolving the slug on every TUI tick.
    std::string url;
  };

  static std::int64_t effective_expires(const Pending& p);

  void ensure_csv_header();
  void ensure_pending_file();
  void ensure_stats_file();

  /** CSV rows are authoritative for wins / resolved / recent window when present. */
  void rebuild_ledger_from_csv_locked();
  void load_ledger_from_stats_json_locked();
  void load_ledger_on_startup();
  void persist_stats_locked();

  void load_pending_locked();
  void save_pending_locked() const;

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

  std::deque<std::uint8_t> recent_resolved_wins_;
  // All-time realized PnL across resolved YES BUYs (USD, signed). Persisted
  // alongside wins/resolved in stats.json (schema 2). Schema-1 readers tolerate
  // a missing field and start from 0. the cumulative figure recovers as new
  // settlements happen.
  double total_pnl_usd_ = 0.0;
  std::string last_question_;
  bool last_won_ = false;
  double last_pnl_usd_ = 0.0;
  std::int64_t last_resolved_at_ = 0;
  bool gate_enabled_ = false;
  double gate_min_win_rate_ = 0.55;
  int gate_min_resolved_ = 8;
  int gate_lookback_ = 30;
  RiskEngine* risk_engine_ = nullptr;
  std::unique_ptr<bot::util::ProcessLock> writer_lock_;
};
