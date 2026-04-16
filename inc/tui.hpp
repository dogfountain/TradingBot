#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "types.hpp"

struct TuiUiRow {
  std::string market_id;
  std::string t, act, price, p, ev, ttl, q;
  /** Raw LLM / Ollama reply (empty if none). */
  std::string llm;
  /** Polymarket frontend URL (OSC-8 hyperlink target); "" suppresses link. */
  std::string url;
};

/** BUY outcome HUD (pushed from main each poll. no disk read in renderer). */
struct BuyOutcomeHud {
  bool tracked = false;
  int wins = 0;
  int resolved = 0;
  int pending = 0;
  int recent_wins = 0;
  int recent_n = 0;
  /** Cumulative realized PnL (USD, signed) across all resolved BUYs. */
  double total_pnl_usd = 0.0;
  /** Most recent settlement summary (empty when nothing resolved yet). */
  std::string last_question;
  bool last_won = false;
  double last_pnl_usd = 0.0;
  std::int64_t last_resolved_at = 0;
};

/** Pending row for the dedicated Pending panel. */
struct TuiPendingRow {
  std::string market_id;
  std::string question;
  std::int64_t signal_time = 0;
  std::int64_t expires_at = 0;
  double entry_yes_price = 0.0;
  double entry_stake_usd = 0.0;
  /** Polymarket frontend URL (OSC-8 hyperlink target); "" suppresses link. */
  std::string url;
};

/** RiskEngine-backed live counters for the Stats panel. */
struct RiskHud {
  bool present = false;
  std::size_t open_positions = 0;
  int trades_today = 0;
  int max_daily_trades = 0;
  double net_pnl_today_usd = 0.0;
  double max_daily_net_loss_usd = 0.0;
  double max_exposure_per_market_usd = 0.0;
};

/** Per-session counters owned by the run-loop, reset on bot restart. */
struct SessionHud {
  std::uint64_t polls = 0;
  std::uint64_t signals_buy = 0;
  std::uint64_t signals_skip = 0;
  std::uint64_t executed = 0;
  std::uint64_t risk_blocked = 0;
  std::uint64_t exec_failed = 0;
  /** Set when the most recent poll executed >0 BUYs (helps the eye notice). */
  int last_poll_executed = 0;
  int last_poll_buy_attempted = 0;
};

struct TuiShared {
  std::mutex mu;
  std::vector<TuiUiRow> recent;
  std::string poll_error;
  bool poll_ok = true;
  std::string log_path;
  int poll_sec = 10;
  /** Set before run_tui: LLM status line (local Ollama vs off). */
  std::string llm_banner;
  /** Incremented each time markets are fetched (Status panel should move). */
  uint64_t poll_seq = 0;
  std::time_t last_poll_at = 0;
  size_t last_market_count = 0;
  static constexpr size_t kMaxRecent = 200;

  /** First row index in Recent signals + LLM lists (same window for both). */
  int mid_scroll_top = 0;
  /** When true, keep scrolled to newest rows. wheel up clears this. */
  bool mid_follow_tail = true;
  /** Last max visible rows (for PageUp/PageDown in event handler). */
  int mid_last_max_visible = 10;
  /** One-line summary of the last completed poll (EV / ranking stats). */
  std::string scan_summary_line;
  BuyOutcomeHud buy_outcomes;
  RiskHud risk;
  SessionHud session;
  std::vector<TuiPendingRow> pending_rows;

  /** Last Polymarket Gamma fetch (main loop updates each poll when TUI on). */
  bool api_polymarket_got = false;
  bool api_polymarket_ok = false;
  int api_polymarket_ms = 0;
  /** Binance public API: off when BINANCE_SPOT_ENABLE=0, else ping result. */
  bool api_binance_cfg_on = true;
  bool api_binance_got = false;
  bool api_binance_ok = false;
  int api_binance_ms = 0;
  /** True during inter-poll sleep (countdown). false while fetch+LLM work runs. */
  bool poll_in_sleep = false;
  std::chrono::steady_clock::time_point next_poll_deadline{};
  std::chrono::steady_clock::time_point poll_work_start{};
  bool poll_work_started = false;
};

void tui_push_log(TuiShared* tui, const MarketSnapshot& market, double price,
                  double p, bool cache_hit, bool filter_passed,
                  const Decision& decision, double ttl_sec,
                  std::string_view llm_reply = {},
                  std::string_view skip_reason = {});

void tui_set_poll_error(TuiShared* tui, const std::string& err);
void tui_clear_poll_error(TuiShared* tui);
void tui_on_poll_started(TuiShared* tui, size_t market_count);
void tui_set_scan_summary(TuiShared* tui, std::string line);
/** Updates outcome queue + win-rate + lifetime PnL (from `BuyOutcomeTracker`). */
void tui_set_buy_outcomes(TuiShared* tui, BuyOutcomeHud hud);
/** Pushes the latest pending list (newest first. small N for the panel). */
void tui_set_pending_rows(TuiShared* tui, std::vector<TuiPendingRow> rows);
/** Updates RiskEngine counters used by the Stats panel. */
void tui_set_risk(TuiShared* tui, RiskHud risk);
/** Updates per-session counters. */
void tui_set_session(TuiShared* tui, SessionHud session);
void tui_set_polymarket_ping(TuiShared* tui, bool ok, int latency_ms);
/** When `enabled` is false, TUI shows Binance as disabled (no ping). */
void tui_set_binance_ping(TuiShared* tui, bool enabled, bool ok, int latency_ms);
/** Call at start of each bot-loop iteration (before fetch). */
void tui_begin_poll_iteration(TuiShared* tui);
/** Call right before sleeping until next poll (enables countdown in API panel). */
void tui_begin_poll_sleep(TuiShared* tui, int poll_sec);

void run_tui(TuiShared& state, std::atomic<bool>& g_run);

/** Call from SIGINT/SIGTERM handler when embedded TUI is active. */
void tui_on_sigint();
