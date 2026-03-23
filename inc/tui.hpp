#pragma once

#include <atomic>
#include <cstdint>
#include <ctime>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "types.hpp"

struct TuiUiRow {
  std::string market_id;
  std::string t, act, price, p, ev, ttl, roll, q;
  /** Raw LLM / Ollama reply (empty if none). */
  std::string llm;
};

struct TuiShared {
  std::mutex mu;
  std::vector<TuiUiRow> recent;
  std::vector<double> bankroll_hist;
  std::vector<double> ev_hist;
  std::string poll_error;
  bool poll_ok = true;
  std::string log_path;
  /** When set, TUI reads rolling BUY outcome win rate from these paths. */
  std::string outcome_stats_path;
  std::string outcome_pending_path;
  int poll_sec = 60;
  /** Set before run_tui: LLM status line (local Ollama vs off). */
  std::string llm_banner;
  /** Incremented each time markets are fetched (Status panel should move). */
  uint64_t poll_seq = 0;
  std::time_t last_poll_at = 0;
  size_t last_market_count = 0;
  static constexpr size_t kMaxRecent = 200;
  static constexpr size_t kMaxHist = 512;

  /** First row index in Recent signals + LLM lists (same window for both). */
  int mid_scroll_top = 0;
  /** When true, keep scrolled to newest rows; wheel up clears this. */
  bool mid_follow_tail = true;
  /** Last max visible rows (for PageUp/PageDown in event handler). */
  int mid_last_max_visible = 10;
  /** One-line summary of the last completed poll (EV / ranking stats). */
  std::string scan_summary_line;
};

void tui_push_log(TuiShared* tui, const MarketSnapshot& market, double price,
                  double p, bool cache_hit, bool filter_passed,
                  const Decision& decision, double bankroll, double loss_today,
                  double ttl_sec, std::string_view llm_reply = {},
                  std::string_view skip_reason = {});

void tui_set_poll_error(TuiShared* tui, const std::string& err);
void tui_clear_poll_error(TuiShared* tui);
void tui_on_poll_started(TuiShared* tui, size_t market_count);
void tui_set_scan_summary(TuiShared* tui, std::string line);

void run_tui(TuiShared& state, std::atomic<bool>& g_run);

/** Call from SIGINT/SIGTERM handler when embedded TUI is active. */
void tui_on_sigint();
