#include "app/run_loop.hpp"

#include "binance_spot.hpp"
#include "curl_http_client.hpp"
#include "llm_client.hpp"
#include "llm_memory.hpp"
#include "logger.hpp"
#include "outcome_tracker.hpp"
#include "polymarket_client.hpp"
#include "probability_cache.hpp"
#include "risk_engine.hpp"
#include "strategy.hpp"
#include "trade_executor.hpp"
#include "tui.hpp"
#include "types.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace bot::app {

namespace {

double signal_ttl_sec(const MarketSnapshot& m, const Decision& d) noexcept {
  if (m.expires_at <= 0) return -1.0;
  const std::time_t t = static_cast<std::time_t>(d.timestamp);
  if (m.expires_at <= t) return 0.0;
  return static_cast<double>(m.expires_at - t);
}

void tui_sync_outcome_hud(TuiShared* tui, BuyOutcomeTracker* outcomes) {
  if (!tui) return;
  BuyOutcomeHud h{};
  if (outcomes) {
    h.tracked = true;
    const OutcomeHudSnapshot s = outcomes->hud_snapshot();
    h.wins = s.wins;
    h.resolved = s.resolved;
    h.pending = s.pending;
    h.recent_wins = s.recent_wins;
    h.recent_n = s.recent_n;
    h.total_pnl_usd = s.total_pnl_usd;
    h.last_question = s.last_question;
    h.last_won = s.last_won;
    h.last_pnl_usd = s.last_pnl_usd;
    h.last_resolved_at = s.last_resolved_at;
  }
  tui_set_buy_outcomes(tui, std::move(h));

  std::vector<TuiPendingRow> rows;
  if (outcomes) {
    auto snap = outcomes->pending_snapshot(8);
    rows.reserve(snap.size());
    for (auto& p : snap) {
      TuiPendingRow r;
      r.market_id = std::move(p.market_id);
      r.question = std::move(p.question);
      r.signal_time = p.signal_time;
      r.expires_at = p.expires_at;
      r.entry_yes_price = p.entry_yes_price;
      r.entry_stake_usd = p.entry_stake_usd;
      r.url = std::move(p.url);
      rows.push_back(std::move(r));
    }
  }
  tui_set_pending_rows(tui, std::move(rows));
}

void tui_sync_risk_hud(TuiShared* tui, RiskEngine& risk) {
  if (!tui) return;
  RiskHud h{};
  h.present = true;
  h.open_positions = risk.get_open_position_count();
  h.trades_today = risk.get_trades_today();
  h.max_daily_trades = risk.get_max_daily_trades();
  h.net_pnl_today_usd = risk.get_daily_net_pnl_usd();
  h.max_daily_net_loss_usd = risk.get_max_daily_net_loss_usd();
  h.max_exposure_per_market_usd = risk.get_max_exposure_per_market_usd();
  tui_set_risk(tui, std::move(h));
}

}  // namespace

void run_bot_loop(const AppConfig& cfg, PolymarketClient& pm,
                  ProbabilityCache& prob_cache, LLMClient* llm,
                  RiskEngine& risk, TradeExecutor& executor,
                  CsvLogger& logger, BuyOutcomeTracker* outcomes,
                  TuiShared* tui, std::atomic<bool>& run,
                  CurlHttpClient& binance_http) {
  const MarketFilter& filter = cfg.filter;
  StrategyConfig strat = cfg.strategy;
  const int poll_sec = cfg.poll_interval_sec;
  const bool binance_spot_enabled = cfg.binance_spot_enable;
  const bool show_rejected = cfg.filter_show_rejected;
  const bool skip_low_conf = cfg.llm.skip_low_confidence;
  const int scan_top_buys = cfg.scan_top_buys_per_poll;
  const bool log_each_market_as_done = (scan_top_buys <= 0);
  const double shrink_w = cfg.llm.model_shrink_to_market;

  SessionHud session{};
  while (run) {
    if (tui) tui_begin_poll_iteration(tui);
    if (outcomes) outcomes->poll(pm);
    if (tui) {
      tui_sync_outcome_hud(tui, outcomes);
      tui_sync_risk_hud(tui, risk);
    }
    const std::time_t now = std::time(nullptr);
    std::vector<MarketSnapshot> markets;
    try {
      const auto t_pm = std::chrono::steady_clock::now();
      markets = pm.get_active_markets(filter);
      const int poly_ms = static_cast<int>(
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now() - t_pm)
              .count());
      if (tui) {
        tui_set_polymarket_ping(tui, true, poly_ms);
        if (binance_spot_enabled) {
          const auto t_bn = std::chrono::steady_clock::now();
          try {
            binance_ping_api(binance_http);
            const int bn_ms = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - t_bn)
                    .count());
            tui_set_binance_ping(tui, true, true, bn_ms);
          } catch (const std::exception& e) {
            (void)e;
            tui_set_binance_ping(tui, true, false, 0);
          }
        } else {
          tui_set_binance_ping(tui, false, false, 0);
        }
      }
    } catch (const std::exception& e) {
      if (tui) {
        tui_set_polymarket_ping(tui, false, 0);
        tui_set_poll_error(tui, e.what());
        tui_sync_outcome_hud(tui, outcomes);
        tui_sync_risk_hud(tui, risk);
        tui_begin_poll_sleep(tui, poll_sec);
      } else {
        std::cerr << "Polymarket fetch error: " << e.what() << "\n";
      }
      for (int i = 0; i < poll_sec * 10 && run; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }
    if (tui) tui_clear_poll_error(tui);

    const std::size_t n_gamma = markets.size();
    if (!show_rejected) {
      markets.erase(std::remove_if(markets.begin(), markets.end(),
                                   [&](const MarketSnapshot& m) {
                                     return !should_query_llm(m, filter, now);
                                   }),
                    markets.end());
    }
    if (tui) tui_on_poll_started(tui, markets.size());

    std::string buy_memory;
    if (llm && cfg.llm.buy_memory_enable) {
      std::string mem_path = cfg.llm.buy_memory_path;
      if (mem_path.empty())
        mem_path = llm_memory_path_from_csv(cfg.outcomes.csv_path);
      buy_memory = load_buy_memory_for_prompt(mem_path);
    }

    struct Work {
      MarketSnapshot market;
      double price = 0.0;
      double p = 0.0;
      bool cache_hit = false;
      bool filter_passed = false;
      bool needs_llm = false;
      std::string llm_excerpt;
      LlmConfidence conf = LlmConfidence::Unknown;
      Decision decision{};
      const char* skip_reason = nullptr;
    };

    prob_cache.purge_expired();
    SpotPriceCache binance_cache;
    std::vector<Work> work;
    work.reserve(markets.size());

    // Phase 1 (sequential, fast): classify each market into "cached", "no
    // LLM", or "needs LLM". No network calls happen here so this loop is
    // tight even on cold-cache polls. Items needing an LLM round-trip are
    // collected and dispatched in Phase 2 below.
    for (const auto& market : markets) {
      const double price = market.yes_price;
      const bool filter_passed = should_query_llm(market, filter, now);
      if (show_rejected && !filter_passed) {
        const Decision d = Decision::skip(Decision::Reason::Unknown);
        logger.log(market, price, price, false, false, d,
                   risk.get_loss_today_usd(), strat,
                   signal_ttl_sec(market, d));
        tui_push_log(tui, market, price, price, false, false, d,
                     signal_ttl_sec(market, d), "— (pre-filter)");
        continue;
      }

      Work w;
      w.market = market;
      w.price = price;
      w.filter_passed = filter_passed;
      std::optional<double> cached = prob_cache.get(market.id);
      if (cached.has_value()) {
        w.cache_hit = true;
        w.p = *cached;
        w.llm_excerpt = "(cached p)";
      } else if (!llm) {
        w.cache_hit = false;
        w.p = price;
        w.llm_excerpt = "— (no LLM)";
      } else {
        // Defer the actual chat-completion to Phase 2 so we can fan it out.
        w.cache_hit = false;
        w.needs_llm = true;
        w.p = price;  // placeholder. overwritten by worker
      }
      work.push_back(std::move(w));
    }

    // Phase 2 (parallel): drain pending LLM tasks across N worker threads.
    // Each worker owns its own LLMClient and CurlHttpClient so no state is
    // shared across threads except the (already mutex-guarded) caches and
    // the per-Work result slot. With OLLAMA_NUM_PARALLEL>=N (or llama.cpp
    // --parallel N), the server batches inference and we get near-linear
    // throughput. without it the server queues but we still hide HTTP
    // round-trip latency.
    if (llm) {
      std::vector<std::size_t> need;
      need.reserve(work.size());
      for (std::size_t i = 0; i < work.size(); ++i) {
        if (work[i].needs_llm) need.push_back(i);
      }
      if (!need.empty()) {
        const int requested = cfg.llm.concurrency;
        const int nthr = std::clamp(
            requested, 1, static_cast<int>(need.size()));
        auto run_one = [&](Work& w, LLMClient& client,
                           CurlHttpClient& bn_http) {
          const SpotPriceContext spot = spot_for_question(
              w.market.question, binance_cache, bn_http, binance_spot_enabled);
          LlmEstimate est =
              client.estimate_probability(w.market, now, spot, buy_memory);
          w.p = est.p;
          w.llm_excerpt =
              est.raw.empty() ? std::string("—") : std::move(est.raw);
          w.conf = est.confidence;
          prob_cache.set(w.market.id, w.p);
        };
        if (nthr <= 1) {
          for (std::size_t idx : need) run_one(work[idx], *llm, binance_http);
        } else {
          std::atomic<std::size_t> next{0};
          std::vector<std::thread> threads;
          threads.reserve(static_cast<std::size_t>(nthr));
          for (int t = 0; t < nthr; ++t) {
            threads.emplace_back([&, t]() {
              (void)t;
              // Per-thread clients: CURL easy handles aren't shareable
              // across threads, and a fresh LLMClient is essentially free
              // (it's a few strings + a curl handle).
              LLMClient worker(cfg.llm.api_key, cfg.llm.url, cfg.llm.model);
              CurlHttpClient bn_http;
              for (;;) {
                const std::size_t k =
                    next.fetch_add(1, std::memory_order_relaxed);
                if (k >= need.size()) break;
                run_one(work[need[k]], worker, bn_http);
              }
            });
          }
          for (auto& th : threads) th.join();
        }
      }
    }

    // Phase 3 (sequential): apply shrink, decide(), confidence/gate skips,
    // then log each row. Order matches Phase 1's classification order so
    // the TUI list is stable.
    for (auto& w : work) {
      if (shrink_w > 0.0) {
        w.p = w.p * (1.0 - shrink_w) + w.price * shrink_w;
        if (w.p < 0.0) w.p = 0.0;
        if (w.p > 1.0) w.p = 1.0;
      }
      Decision decision = decide(w.p, w.price, strat);
      const char* skip_reason = nullptr;
      if (skip_low_conf && !w.cache_hit && llm &&
          w.conf == LlmConfidence::Low &&
          decision.action == Decision::Action::BUY) {
        decision = Decision::skip_with_ev(decision.ev,
                                          Decision::Reason::LowConfidence);
        skip_reason = "low_confidence";
      }
      if (decision.action == Decision::Action::BUY && outcomes &&
          !outcomes->allows_buy()) {
        decision = Decision::skip_with_ev(decision.ev,
                                          Decision::Reason::GateBlocked);
        skip_reason = "gate";
      }
      w.decision = decision;
      w.skip_reason = skip_reason;
      if (log_each_market_as_done) {
        logger.log(w.market, w.price, w.p, w.cache_hit, w.filter_passed,
                   w.decision, risk.get_loss_today_usd(), strat,
                   signal_ttl_sec(w.market, w.decision), w.skip_reason);
        tui_push_log(tui, w.market, w.price, w.p, w.cache_hit, w.filter_passed,
                     w.decision, signal_ttl_sec(w.market, w.decision),
                     w.llm_excerpt,
                     w.skip_reason ? std::string_view(w.skip_reason)
                                   : std::string_view());
      }
    }

    if (scan_top_buys > 0 && !work.empty()) {
      std::vector<std::size_t> buy_idx;
      for (std::size_t i = 0; i < work.size(); ++i) {
        if (work[i].decision.action == Decision::Action::BUY &&
            work[i].skip_reason == nullptr)
          buy_idx.push_back(i);
      }
      std::sort(buy_idx.begin(), buy_idx.end(),
                [&](std::size_t a, std::size_t b) {
                  return work[a].decision.ev > work[b].decision.ev;
                });
      for (std::size_t k = static_cast<std::size_t>(scan_top_buys);
           k < buy_idx.size(); ++k) {
        const std::size_t i = buy_idx[k];
        work[i].decision = Decision::skip_with_ev(
            work[i].decision.ev, Decision::Reason::NotTopEv);
        work[i].skip_reason = "not_top_ev";
      }
    }

    int n_buy = 0;
    int n_low = 0;
    int n_not_top = 0;
    for (const auto& w : work) {
      if (w.decision.action == Decision::Action::BUY &&
          w.skip_reason == nullptr)
        ++n_buy;
      if (w.skip_reason && std::strcmp(w.skip_reason, "low_confidence") == 0)
        ++n_low;
      if (w.skip_reason && std::strcmp(w.skip_reason, "not_top_ev") == 0)
        ++n_not_top;
    }

    {
      std::ostringstream scan;
      scan << "SCAN gamma=" << n_gamma << " after_filter=" << work.size()
           << " buy=" << n_buy << " low_conf=" << n_low
           << " not_top_ev=" << n_not_top
           << "  (min_ev=" << strat.min_ev_threshold
           << " kelly=" << strat.kelly_fraction << ")";
      if (n_gamma > 0u && work.empty()) {
        scan << "  [!] 0 markets passed FILTER_* — set FILTER_MIN_TTL_SEC=0 "
                "and/or FILTER_MIN_VOLUME_USD=0, or FILTER_SHOW_REJECTED=1";
      }
      const std::string line = scan.str();
      if (tui)
        tui_set_scan_summary(tui, line);
      else
        std::cerr << line << "\n";
    }

    int n_buy_for_exec = 0;
    int n_risk_blocked = 0;
    int n_executed = 0;
    int n_exec_failed = 0;
    int n_skips_logged = 0;
    for (auto& w : work) {
      if (!log_each_market_as_done) {
        logger.log(w.market, w.price, w.p, w.cache_hit, w.filter_passed,
                   w.decision, risk.get_loss_today_usd(), strat,
                   signal_ttl_sec(w.market, w.decision), w.skip_reason);
        tui_push_log(tui, w.market, w.price, w.p, w.cache_hit, w.filter_passed,
                     w.decision, signal_ttl_sec(w.market, w.decision),
                     w.llm_excerpt,
                     w.skip_reason ? std::string_view(w.skip_reason)
                                   : std::string_view());
      }
      if (w.decision.action != Decision::Action::BUY) ++n_skips_logged;

      if (w.decision.action != Decision::Action::BUY) continue;
      ++n_buy_for_exec;
      if (!risk.can_execute(w.market.id, w.decision)) {
        ++n_risk_blocked;
        continue;
      }
      if (!executor.execute(w.market.id, w.decision, w.price)) {
        ++n_exec_failed;
        continue;
      }
      risk.record_trade(w.market.id, w.decision, 0.0);
      if (outcomes)
        outcomes->record_buy(w.market, w.decision, w.price, w.llm_excerpt);
      ++n_executed;
      if (tui) {
        tui_sync_outcome_hud(tui, outcomes);
        tui_sync_risk_hud(tui, risk);
      }
    }

    // Session counters: lifetime totals since the bot started, plus
    // per-poll executed/attempted so the Stats panel shows whether the
    // most recent poll actually fired.
    session.polls += 1;
    session.signals_buy += static_cast<std::uint64_t>(n_buy_for_exec);
    session.signals_skip += static_cast<std::uint64_t>(n_skips_logged);
    session.executed += static_cast<std::uint64_t>(n_executed);
    session.risk_blocked += static_cast<std::uint64_t>(n_risk_blocked);
    session.exec_failed += static_cast<std::uint64_t>(n_exec_failed);
    session.last_poll_executed = n_executed;
    session.last_poll_buy_attempted = n_buy_for_exec;
    if (tui) {
      tui_set_session(tui, session);
      tui_sync_outcome_hud(tui, outcomes);
      tui_sync_risk_hud(tui, risk);
    }

    if (tui) tui_begin_poll_sleep(tui, poll_sec);
    for (int i = 0; i < poll_sec * 10 && run; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

}  // namespace bot::app
