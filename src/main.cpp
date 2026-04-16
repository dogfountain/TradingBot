#include "app/config.hpp"
#include "app/run_loop.hpp"
#include "app/signal_handling.hpp"

#include "curl_http_client.hpp"
#include "llm_client.hpp"
#include "logger.hpp"
#include "ollama_launcher.hpp"
#include "outcome_tracker.hpp"
#include "polymarket_client.hpp"
#include "probability_cache.hpp"
#include "risk_engine.hpp"
#include "strategy.hpp"
#include "trade_executor.hpp"
#include "tui.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

namespace {

std::atomic<bool> g_run{true};

}  // namespace

int main() {
  using bot::app::AppConfig;

  bot::app::load_dotenv_if_present();
  bot::app::install_shutdown_handlers(g_run);

  AppConfig cfg;
  try {
    cfg = bot::app::load_from_env();
  } catch (const bot::app::ConfigError& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 2;
  }

  if (!cfg.paper_trading) {
    std::fprintf(
        stderr,
        "[config] PAPER_TRADING=0 is not supported: live order placement "
        "against Polymarket CLOB is not implemented in this build. Run with "
        "PAPER_TRADING=1 (default) or remove the env var.\n");
    return 2;
  }

  PolymarketClient pm(cfg.polymarket.api_base, cfg.polymarket.api_key,
                      cfg.polymarket.builder_creds,
                      cfg.polymarket.use_builder_on_http,
                      cfg.polymarket.markets_limit,
                      cfg.polymarket.markets_pages);

  std::unique_ptr<LLMClient> llm;
  if (cfg.llm.enabled && cfg.llm.local) {
    ensure_local_ollama_running(cfg.llm.url);
    llm = std::make_unique<LLMClient>(cfg.llm.api_key, cfg.llm.url,
                                      cfg.llm.model);
  } else if (cfg.llm.enabled) {
    std::fprintf(stderr,
                 "No LLM configured (set LOCAL_LLM=1 with Ollama, or "
                 "USE_LLM=0): using market price as p (no edge).\n");
  } else {
    std::fprintf(stderr,
                 "USE_LLM=0: using market price as p (no edge).\n");
  }

  RiskEngine risk(cfg.risk);
  TradeExecutor executor(ExecutionMode::Paper);

  CsvLogger logger(cfg.log_csv_path);

  std::unique_ptr<BuyOutcomeTracker> outcomes;
  if (cfg.outcomes.enabled) {
    outcomes = std::make_unique<BuyOutcomeTracker>(
        cfg.outcomes.csv_path, cfg.outcomes.pending_path,
        cfg.outcomes.grace_after_end_sec, cfg.outcomes.abandon_after_sec,
        &risk);
  }

  ProbabilityCache prob_cache(cfg.prob_cache_ttl_sec);
  CurlHttpClient binance_http;

  if (!cfg.embed_tui) {
    if (cfg.polymarket.use_builder_auth &&
        cfg.polymarket.builder_creds.has_value()) {
      std::fprintf(stderr,
                   "Polymarket Builder HMAC signing enabled (POLY_BUILDER_* "
                   "headers).\n");
    }
    std::fprintf(stderr,
                 "Polymarket AI Bot — poll every %ds — log %s\n",
                 cfg.poll_interval_sec, cfg.log_csv_path.c_str());
  }

#ifdef HAVE_FTXUI
  if (cfg.embed_tui) {
    TuiShared tui;
    tui.log_path = cfg.log_csv_path;
    tui.poll_sec = cfg.poll_interval_sec;
    if (llm)
      tui.llm_banner = "LLM: active (local)";
    else if (cfg.llm.enabled)
      tui.llm_banner =
          "LLM: OFF — set LOCAL_LLM=1 (Ollama) or USE_LLM=0 (see .env)";
    else
      tui.llm_banner = "LLM: disabled (USE_LLM=0)";

    std::thread worker([&]() {
      try {
        bot::app::run_bot_loop(cfg, pm, prob_cache, llm.get(), risk, executor,
                               logger, outcomes.get(), &tui, g_run,
                               binance_http);
      } catch (const std::exception& e) {
        std::fprintf(stderr, "[worker] unhandled exception: %s\n", e.what());
        g_run = false;
      }
    });
    run_tui(tui, g_run);
    g_run = false;
    worker.join();
    return 0;
  }
#endif

  try {
    bot::app::run_bot_loop(cfg, pm, prob_cache, llm.get(), risk, executor,
                           logger, outcomes.get(), nullptr, g_run,
                           binance_http);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "[main] unhandled exception: %s\n", e.what());
    return 1;
  }
  return 0;
}
