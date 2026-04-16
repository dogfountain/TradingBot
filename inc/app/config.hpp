#pragma once

#include "polymarket_builder_auth.hpp"
#include "risk_engine.hpp"
#include "strategy.hpp"
#include "types.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace bot::app {

/**
 * Thrown by strict env parsers on malformed values. main() catches and
 * aborts with a clear message. tests can assert on `.what()`.
 */
class ConfigError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

/**
 * Strict environment-variable parsers.
 *
 * Unlike the old `atoi`/`strtod` calls, these reject NaN, infinity, non-
 * numeric junk, and values outside `[min, max]`. Booleans accept exactly
 * `0/1/true/false/yes/no/on/off` (case-insensitive). anything else is a
 * ConfigError so typos don't silently fall back to the default.
 *
 * Missing or empty variables return `dflt` unchanged.
 */
int parse_int(const char* key, int dflt, int min, int max);
double parse_double(const char* key, double dflt, double min, double max);
bool parse_bool(const char* key, bool dflt);
std::string parse_string(const char* key, std::string dflt);
/** Comma-separated tokens. blanks/whitespace are trimmed out. */
std::vector<std::string> parse_csv_tokens(const char* key);

/** Load first `.env` found: cwd, then ./, ././, .... Never overwrites an
 * already-set env var. */
void load_dotenv_if_present();

struct PolymarketSettings {
  std::string api_base;
  std::string api_key;
  int markets_limit = 200;
  int markets_pages = 1;
  bool use_builder_auth = true;
  bool is_gamma_public = false;
  bool use_builder_on_http = false;
  std::optional<PolymarketBuilderCreds> builder_creds;
};

struct LlmSettings {
  bool enabled = true;
  bool local = false;
  std::string url;
  std::string api_key;
  std::string model;
  bool buy_memory_enable = true;
  bool skip_low_confidence = true;
  std::string buy_memory_path;
  double model_shrink_to_market = 0.0;
  // Number of concurrent chat-completion HTTP requests we dispatch per
  // poll. The server still serializes inference unless it's configured for
  // continuous batching (Ollama: OLLAMA_NUM_PARALLEL=N. llama.cpp: --parallel
  // N). Even with serial server-side execution, raising this past 1 hides
  // request roundtrip latency. Read from LLM_CONCURRENCY (default 1, max 32).
  int concurrency = 1;
};

struct OutcomeSettings {
  bool enabled = true;
  std::string csv_path;
  std::string pending_path;
  int grace_after_end_sec = 0;
  int abandon_after_sec = 864000;
};

struct AppConfig {
  PolymarketSettings polymarket;
  StrategyConfig strategy;
  MarketFilter filter;
  RiskConfig risk;
  LlmSettings llm;
  OutcomeSettings outcomes;
  int prob_cache_ttl_sec = 300;
  int poll_interval_sec = 10;
  bool binance_spot_enable = true;
  bool filter_show_rejected = false;
  int scan_top_buys_per_poll = 0;
  std::string log_csv_path;
  bool paper_trading = true;
  bool embed_tui = true;
  bool risk_daily_rolling = false;
};

/** Read entire config from the current process environment, throwing
 * `ConfigError` on any malformed value. `.env` should already be loaded. */
AppConfig load_from_env();

}  // namespace bot::app
