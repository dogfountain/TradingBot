#include "binance_spot.hpp"
#include "curl_http_client.hpp"
#include "llm_client.hpp"
#include "ollama_launcher.hpp"
#include "logger.hpp"
#include "outcome_tracker.hpp"
#include "polymarket_builder_auth.hpp"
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
#include <cstdlib>
#include <csignal>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

std::atomic<bool> g_run{true};

void trim_in_place(std::string& s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r'))
    s.erase(0, 1);
  while (!s.empty() &&
         (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
    s.pop_back();
  }
}

/** Load first `.env` found: cwd, then ../, ../../, … so `build/bot` still picks repo `.env`. */
void load_dotenv_if_present() {
  std::string prefix;
  for (int depth = 0; depth < 12; ++depth) {
    const std::string path = prefix + ".env";
    std::ifstream in(path);
    if (!in) {
      prefix += "../";
      continue;
    }
    std::string line;
    while (std::getline(in, line)) {
    trim_in_place(line);
    if (line.empty() || line[0] == '#') continue;
    if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
        static_cast<unsigned char>(line[1]) == 0xBB &&
        static_cast<unsigned char>(line[2]) == 0xBF) {
      line.erase(0, 3);
      trim_in_place(line);
    }
    if (line.rfind("export ", 0) == 0) {
      line = line.substr(7);
      trim_in_place(line);
    }
    const std::size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string key = line.substr(0, eq);
    std::string val = line.substr(eq + 1);
    trim_in_place(key);
    trim_in_place(val);
    if (key.empty()) continue;
    if (val.size() >= 2u && val.front() == '"' && val.back() == '"') {
      val = val.substr(1, val.size() - 2);
    } else if (val.size() >= 2u && val.front() == '\'' && val.back() == '\'') {
      val = val.substr(1, val.size() - 2);
    }
    if (std::getenv(key.c_str()) != nullptr) continue;
#ifndef _WIN32
    if (setenv(key.c_str(), val.c_str(), 0) != 0) {
    }
#endif
    }
    return;
  }
}


void on_sigint(int) {
  g_run = false;
  tui_on_sigint();
}

const char* env_or(const char* key, const char* dflt) {
  const char* v = std::getenv(key);
  return (v && v[0]) ? v : dflt;
}

int env_int(const char* key, int dflt) {
  const char* v = std::getenv(key);
  if (!v || !v[0]) return dflt;
  return std::atoi(v);
}

double env_double(const char* key, double dflt) {
  const char* v = std::getenv(key);
  if (!v || !v[0]) return dflt;
  return std::strtod(v, nullptr);
}

bool env_bool(const char* key, bool dflt) {
  const char* v = std::getenv(key);
  if (!v || !v[0]) return dflt;
  if (std::strcmp(v, "1") == 0) return true;
  if (std::strcmp(v, "0") == 0) return false;
  return dflt;
}

/** Comma-separated tokens from env (e.g. `bitcoin,btc,ethereum`). */
void collect_csv_tokens(const char* key, std::vector<std::string>& out) {
  const char* v = std::getenv(key);
  if (!v || !v[0]) return;
  std::string rest = v;
  while (!rest.empty()) {
    const std::size_t comma = rest.find(',');
    std::string piece =
        comma == std::string::npos ? rest : rest.substr(0, comma);
    trim_in_place(piece);
    if (!piece.empty()) out.push_back(std::move(piece));
    if (comma == std::string::npos) break;
    rest = rest.substr(comma + 1);
  }
}

/** Seconds from signal time to market end (Gamma endDate); -1 if unknown. */
double signal_ttl_sec(const MarketSnapshot& m, const Decision& d) noexcept {
  if (m.expires_at <= 0) return -1.0;
  const std::time_t t = static_cast<std::time_t>(d.timestamp);
  if (m.expires_at <= t) return 0.0;
  return static_cast<double>(m.expires_at - t);
}

void run_bot_loop(PolymarketClient& pm, const MarketFilter& filter,
                  StrategyConfig& strat, ProbabilityCache& prob_cache,
                  LLMClient* llm, RiskEngine& risk, TradeExecutor& executor,
                  CsvLogger& logger, BuyOutcomeTracker* outcomes,
                  TuiShared* tui, std::atomic<bool>& run, int poll_sec,
                  CurlHttpClient& binance_http, bool binance_spot_enabled) {
  while (run) {
    if (outcomes) outcomes->poll(pm);
    const std::time_t now = std::time(nullptr);
    std::vector<MarketSnapshot> markets;
    try {
      markets = pm.get_active_markets(filter);
    } catch (const std::exception& e) {
      if (tui) {
        tui_set_poll_error(tui, e.what());
      } else {
        std::cerr << "Polymarket fetch error: " << e.what() << "\n";
      }
      for (int i = 0; i < poll_sec * 10 && run; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }
    if (tui) tui_clear_poll_error(tui);

    const bool show_rejected = env_bool("FILTER_SHOW_REJECTED", false);
    const std::size_t n_gamma = markets.size();
    // Drop markets that fail question/TTL/price filters so they never appear in
    // the TUI or CSV (they were previously logged as SKIP "pre-filter").
    // Set FILTER_SHOW_REJECTED=1 to restore logging every fetched market.
    if (!show_rejected) {
      markets.erase(
          std::remove_if(
              markets.begin(), markets.end(),
              [&](const MarketSnapshot& m) {
                return !should_query_llm(m, filter, now);
              }),
          markets.end());
    }
    if (tui) tui_on_poll_started(tui, markets.size());

    const bool skip_low_conf = env_bool("LLM_SKIP_LOW_CONFIDENCE", true);
    const int scan_top_buys = env_int("SCAN_TOP_BUYS_PER_POLL", 0);
    /** When false, BUY/SKIP can change after the full scan (not_top_ev); log once at end. */
    const bool log_each_market_as_done = (scan_top_buys <= 0);
    const double shrink_w = env_double("MODEL_SHRINK_TO_MARKET", 0.0);

    struct Work {
      MarketSnapshot market;
      double price = 0.0;
      double p = 0.0;
      bool cache_hit = false;
      bool filter_passed = false;
      std::string llm_excerpt;
      LlmConfidence conf = LlmConfidence::Unknown;
      Decision decision{};
      const char* skip_reason = nullptr;
    };

    std::unordered_map<std::string, SpotPriceContext> binance_cache;
    std::vector<Work> work;
    work.reserve(markets.size());

    for (const auto& market : markets) {
      const double price = market.yes_price;
      const bool filter_passed = should_query_llm(market, filter, now);
      if (show_rejected && !filter_passed) {
        const Decision d = Decision::skip();
        logger.log(market, price, price, false, false, d, risk.get_bankroll(),
                   risk.get_loss_today_usd(), strat, signal_ttl_sec(market, d));
        tui_push_log(tui, market, price, price, false, false, d,
                     risk.get_bankroll(), risk.get_loss_today_usd(),
                     signal_ttl_sec(market, d), "— (pre-filter)");
        continue;
      }

      std::optional<double> cached = prob_cache.get(market.id);
      bool cache_hit = cached.has_value();
      double p = price;
      std::string llm_excerpt;
      LlmConfidence conf = LlmConfidence::Unknown;
      if (cache_hit) {
        p = *cached;
        llm_excerpt = "(cached p)";
      } else if (llm) {
        const SpotPriceContext spot = spot_for_question(
            market.question, binance_cache, binance_http, binance_spot_enabled);
        LlmEstimate est = llm->estimate_probability(market, now, spot);
        p = est.p;
        llm_excerpt = std::move(est.raw);
        conf = est.confidence;
        if (llm_excerpt.empty()) llm_excerpt = "—";
        prob_cache.set(market.id, p);
      } else {
        p = price;
        llm_excerpt = "— (no LLM)";
      }

      if (shrink_w > 0.0) {
        p = p * (1.0 - shrink_w) + price * shrink_w;
        if (p < 0.0) p = 0.0;
        if (p > 1.0) p = 1.0;
      }

      Decision decision = decide(p, price, risk.get_bankroll(), strat);
      const char* skip_reason = nullptr;

      if (skip_low_conf && !cache_hit && llm &&
          conf == LlmConfidence::Low) {
        decision = Decision::skip_with_ev(decision.ev);
        skip_reason = "low_confidence";
      }

      if (decision.action == Decision::Action::BUY && outcomes &&
          !outcomes->allows_buy()) {
        decision = Decision::skip_with_ev(decision.ev);
        skip_reason = "gate";
      }

      work.push_back(Work{market, price, p, cache_hit, filter_passed,
                          std::move(llm_excerpt), conf, decision, skip_reason});
      if (log_each_market_as_done) {
        const Work& w = work.back();
        logger.log(w.market, w.price, w.p, w.cache_hit, w.filter_passed,
                   w.decision, risk.get_bankroll(), risk.get_loss_today_usd(),
                   strat, signal_ttl_sec(w.market, w.decision), w.skip_reason);
        tui_push_log(tui, w.market, w.price, w.p, w.cache_hit, w.filter_passed,
                     w.decision, risk.get_bankroll(), risk.get_loss_today_usd(),
                     signal_ttl_sec(w.market, w.decision), w.llm_excerpt,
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
        work[i].decision = Decision::skip_with_ev(work[i].decision.ev);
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

    for (auto& w : work) {
      if (!log_each_market_as_done) {
        logger.log(w.market, w.price, w.p, w.cache_hit, w.filter_passed,
                   w.decision, risk.get_bankroll(), risk.get_loss_today_usd(),
                   strat, signal_ttl_sec(w.market, w.decision), w.skip_reason);
        tui_push_log(tui, w.market, w.price, w.p, w.cache_hit, w.filter_passed,
                     w.decision, risk.get_bankroll(), risk.get_loss_today_usd(),
                     signal_ttl_sec(w.market, w.decision), w.llm_excerpt,
                     w.skip_reason ? std::string_view(w.skip_reason)
                                   : std::string_view());
      }

      if (w.decision.action != Decision::Action::BUY) continue;
      if (outcomes) outcomes->record_buy(w.market, w.decision, w.price);
      if (!risk.can_execute(w.market.id, w.decision)) continue;
      if (!executor.execute(w.market.id, w.decision, w.price)) continue;
      risk.record_trade(w.market.id, w.decision, 0.0);
    }

    for (int i = 0; i < poll_sec * 10 && run; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

}  // namespace

int main() {
  load_dotenv_if_present();
  std::signal(SIGINT, on_sigint);
  std::signal(SIGTERM, on_sigint);

  std::string pm_base =
      env_or("POLYMARKET_API_BASE", "https://gamma-api.polymarket.com/markets");
  const char* pm_tag = std::getenv("POLYMARKET_TAG_ID");
  if (pm_tag && pm_tag[0]) {
    pm_base += (pm_base.find('?') == std::string::npos) ? "?" : "&";
    pm_base += "tag_id=";
    pm_base += pm_tag;
  }
  const std::string pm_key = env_or("POLYMARKET_API_KEY", "");

  std::optional<PolymarketBuilderCreds> builder_creds;
  const char* pbk = std::getenv("POLY_BUILDER_API_KEY");
  const char* pbs = std::getenv("POLY_BUILDER_SECRET");
  const char* pbp = std::getenv("POLY_BUILDER_PASSPHRASE");
  if (pbk && pbk[0] && pbs && pbs[0] && pbp && pbp[0]) {
    builder_creds = PolymarketBuilderCreds{std::string(pbk), std::string(pbs),
                                           std::string(pbp)};
  }
  const bool use_builder_auth =
      env_bool("POLYMARKET_USE_BUILDER_AUTH", true);
  const bool is_gamma_public =
      std::string_view(pm_base).find("gamma-api.polymarket.com") !=
      std::string_view::npos;
  const bool use_builder_on_http =
      use_builder_auth &&
      (!is_gamma_public || env_bool("POLYMARKET_BUILDER_ON_GAMMA", false));

  StrategyConfig strat;
  strat.kelly_fraction = env_double("STRATEGY_KELLY_FRACTION", strat.kelly_fraction);
  strat.min_ev_threshold = env_double("STRATEGY_MIN_EV", strat.min_ev_threshold);
  strat.min_edge = env_double("STRATEGY_MIN_EDGE", strat.min_edge);
  strat.min_bet_size_usd = env_double("STRATEGY_MIN_BET_USD", strat.min_bet_size_usd);
  strat.max_bet_size_usd = env_double("STRATEGY_MAX_BET_USD", strat.max_bet_size_usd);
  strat.fee_rate = env_double("STRATEGY_FEE_RATE", strat.fee_rate);
  strat.max_raw_kelly = env_double("STRATEGY_MAX_RAW_KELLY", strat.max_raw_kelly);

  MarketFilter filter;
  filter.min_volume_usd = env_double("FILTER_MIN_VOLUME_USD", filter.min_volume_usd);
  filter.min_ttl_seconds = env_double("FILTER_MIN_TTL_SEC", filter.min_ttl_seconds);
  filter.max_ttl_seconds = env_double("FILTER_MAX_TTL_SEC", filter.max_ttl_seconds);
  filter.min_yes_price = env_double("FILTER_MIN_YES", filter.min_yes_price);
  filter.max_yes_price = env_double("FILTER_MAX_YES", filter.max_yes_price);
  collect_csv_tokens("FILTER_QUESTION_INCLUDE", filter.question_include_any);
  collect_csv_tokens("FILTER_QUESTION_EXCLUDE", filter.question_exclude_any);

  RiskConfig risk_cfg;
  risk_cfg.initial_bankroll_usd =
      env_double("RISK_INITIAL_BANKROLL_USD", risk_cfg.initial_bankroll_usd);
  risk_cfg.max_exposure_per_market_usd =
      env_double("RISK_MAX_EXPOSURE_PER_MARKET_USD",
                 risk_cfg.max_exposure_per_market_usd);
  risk_cfg.max_daily_loss_usd =
      env_double("RISK_MAX_DAILY_LOSS_USD", risk_cfg.max_daily_loss_usd);
  risk_cfg.max_daily_trades =
      env_int("RISK_MAX_DAILY_TRADES", risk_cfg.max_daily_trades);

  ProbabilityCache prob_cache(env_int("PROB_CACHE_TTL_SEC", 300));

  const int pm_limit = env_int("POLYMARKET_MARKETS_LIMIT", 200);
  const int pm_pages = env_int("POLYMARKET_MARKETS_PAGES", 1);
  PolymarketClient pm(pm_base, pm_key, builder_creds, use_builder_on_http,
                      pm_limit, pm_pages);

  const bool use_llm = env_bool("USE_LLM", true);
  std::unique_ptr<LLMClient> llm;
  if (use_llm && env_bool("LOCAL_LLM", false)) {
    const std::string local_llm_url =
        env_or("LOCAL_LLM_URL",
               "http://127.0.0.1:11434/v1/chat/completions");
    ensure_local_ollama_running(local_llm_url);
    llm = std::make_unique<LLMClient>(
        env_or("LOCAL_LLM_API_KEY", ""), local_llm_url,
        env_or("LOCAL_LLM_MODEL", "llama3.2"));
  } else {
    if (use_llm) {
      std::cerr
          << "No LLM configured (set LOCAL_LLM=1 with Ollama, or USE_LLM=0): "
             "using market price as p (no edge).\n";
    } else {
      std::cerr << "USE_LLM=0: using market price as p (no edge).\n";
    }
  }

  RiskEngine risk(risk_cfg);
  const ExecutionMode exec_mode =
      env_bool("PAPER_TRADING", true) ? ExecutionMode::Paper : ExecutionMode::Live;
  TradeExecutor executor(exec_mode);

  const std::string log_path = env_or("LOG_CSV_PATH", "bot_signals.csv");
  CsvLogger logger(log_path);

  std::string buy_outcome_csv;
  std::string buy_outcome_pending;
  std::unique_ptr<BuyOutcomeTracker> outcomes;
  if (env_bool("TRACK_BUY_OUTCOMES", true)) {
    buy_outcome_csv = env_or("BUY_OUTCOME_CSV", "buy_outcomes.csv");
    buy_outcome_pending =
        env_or("BUY_OUTCOME_PENDING_PATH", "buy_outcomes_pending.json");
    const int grace = env_int("OUTCOME_GRACE_AFTER_END_SEC", 0);
    const int abandon = env_int("OUTCOME_ABANDON_AFTER_SEC", 864000);
    outcomes = std::make_unique<BuyOutcomeTracker>(buy_outcome_csv,
                                                   buy_outcome_pending, grace,
                                                   abandon);
  }

  const int poll_sec = env_int("POLL_INTERVAL_SEC", 60);
  const bool binance_spot_enabled = env_bool("BINANCE_SPOT_ENABLE", true);
  CurlHttpClient binance_http;

#ifdef HAVE_FTXUI
  const bool embed_tui = env_bool("BOT_TUI", true);
#else
  const bool embed_tui = false;
#endif

  if (!embed_tui) {
    if (use_builder_auth && builder_creds.has_value()) {
      std::cerr << "Polymarket Builder HMAC signing enabled (POLY_BUILDER_* "
                   "headers).\n";
    }
    std::cerr << "Polymarket AI Bot — poll every " << poll_sec << "s — log "
              << log_path << "\n";
  }

#ifdef HAVE_FTXUI
  if (embed_tui) {
    TuiShared tui;
    tui.log_path = log_path;
    tui.poll_sec = poll_sec;
    if (llm) {
      tui.llm_banner = "LLM: active (local)";
    } else if (use_llm) {
      tui.llm_banner =
          "LLM: OFF — set LOCAL_LLM=1 (Ollama) or USE_LLM=0 (see .env)";
    } else {
      tui.llm_banner = "LLM: disabled (USE_LLM=0)";
    }
    if (outcomes) {
      tui.outcome_stats_path = outcome_stats_path_from_csv(buy_outcome_csv);
      tui.outcome_pending_path = buy_outcome_pending;
    }
    std::thread worker([&]() {
      run_bot_loop(pm, filter, strat, prob_cache, llm.get(), risk, executor,
                   logger, outcomes.get(), &tui, g_run, poll_sec, binance_http,
                   binance_spot_enabled);
    });
    run_tui(tui, g_run);
    worker.join();
    return 0;
  }
#endif

  run_bot_loop(pm, filter, strat, prob_cache, llm.get(), risk, executor,
               logger, outcomes.get(), nullptr, g_run, poll_sec, binance_http,
               binance_spot_enabled);
  return 0;
}
