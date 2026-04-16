#include "app/config.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#ifndef _WIN32
#include <stdlib.h>
#endif

namespace bot::app {

namespace {

void trim_in_place(std::string& s) {
  while (!s.empty() &&
         (s.front() == ' ' || s.front() == '\t' || s.front() == '\r'))
    s.erase(0, 1);
  while (!s.empty() &&
         (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
    s.pop_back();
}

std::string to_lower_copy(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

const char* env_raw(const char* key) {
  const char* v = std::getenv(key);
  return (v && v[0]) ? v : nullptr;
}

[[noreturn]] void bad(const char* key, const std::string& msg,
                      const std::string& raw) {
  std::ostringstream o;
  o << "[config] " << key << "=" << raw << " — " << msg;
  throw ConfigError(o.str());
}

}  // namespace

int parse_int(const char* key, int dflt, int min, int max) {
  const char* v = env_raw(key);
  if (!v) return dflt;
  errno = 0;
  char* end = nullptr;
  const long parsed = std::strtol(v, &end, 10);
  if (errno != 0 || end == v || (end && *end != '\0'))
    bad(key, "expected an integer", v);
  if (parsed < static_cast<long>(min) || parsed > static_cast<long>(max)) {
    std::ostringstream o;
    o << "must be in [" << min << ", " << max << "]";
    bad(key, o.str(), v);
  }
  return static_cast<int>(parsed);
}

double parse_double(const char* key, double dflt, double min, double max) {
  const char* v = env_raw(key);
  if (!v) return dflt;
  errno = 0;
  char* end = nullptr;
  const double parsed = std::strtod(v, &end);
  if (errno != 0 || end == v || (end && *end != '\0'))
    bad(key, "expected a decimal number", v);
  if (std::isnan(parsed)) bad(key, "NaN is not allowed", v);
  if (std::isinf(parsed)) bad(key, "infinity is not allowed", v);
  if (parsed < min || parsed > max) {
    std::ostringstream o;
    o << "must be in [" << min << ", " << max << "]";
    bad(key, o.str(), v);
  }
  return parsed;
}

bool parse_bool(const char* key, bool dflt) {
  const char* v = env_raw(key);
  if (!v) return dflt;
  const std::string lower = to_lower_copy(std::string(v));
  if (lower == "1" || lower == "true" || lower == "yes" || lower == "on")
    return true;
  if (lower == "0" || lower == "false" || lower == "no" || lower == "off")
    return false;
  bad(key, "expected 0/1/true/false/yes/no/on/off", v);
}

std::string parse_string(const char* key, std::string dflt) {
  const char* v = env_raw(key);
  return v ? std::string(v) : std::move(dflt);
}

std::vector<std::string> parse_csv_tokens(const char* key) {
  std::vector<std::string> out;
  const char* v = env_raw(key);
  if (!v) return out;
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
  return out;
}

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
      } else if (val.size() >= 2u && val.front() == '\'' &&
                 val.back() == '\'') {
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

AppConfig load_from_env() {
  AppConfig c;

  auto& pm = c.polymarket;
  pm.api_base = parse_string(
      "POLYMARKET_API_BASE", "https://gamma-api.polymarket.com/markets");
  if (const char* tag = std::getenv("POLYMARKET_TAG_ID"); tag && tag[0]) {
    pm.api_base +=
        (pm.api_base.find('?') == std::string::npos) ? "?" : "&";
    pm.api_base += "tag_id=";
    pm.api_base += tag;
  }
  pm.api_key = parse_string("POLYMARKET_API_KEY", "");
  pm.markets_limit = parse_int("POLYMARKET_MARKETS_LIMIT", 200, 1, 100000);
  pm.markets_pages = parse_int("POLYMARKET_MARKETS_PAGES", 1, 1, 100);
  pm.use_builder_auth = parse_bool("POLYMARKET_USE_BUILDER_AUTH", true);
  pm.is_gamma_public =
      pm.api_base.find("gamma-api.polymarket.com") != std::string::npos;
  const bool builder_on_gamma =
      parse_bool("POLYMARKET_BUILDER_ON_GAMMA", false);
  pm.use_builder_on_http =
      pm.use_builder_auth && (!pm.is_gamma_public || builder_on_gamma);

  const char* pbk = std::getenv("POLY_BUILDER_API_KEY");
  const char* pbs = std::getenv("POLY_BUILDER_SECRET");
  const char* pbp = std::getenv("POLY_BUILDER_PASSPHRASE");
  if (pbk && pbk[0] && pbs && pbs[0] && pbp && pbp[0]) {
    pm.builder_creds = PolymarketBuilderCreds{
        std::string(pbk), std::string(pbs), std::string(pbp)};
  }

  auto& s = c.strategy;
  s.kelly_fraction =
      parse_double("STRATEGY_KELLY_FRACTION", s.kelly_fraction, 0.0, 1.0);
  s.min_ev_threshold =
      parse_double("STRATEGY_MIN_EV", s.min_ev_threshold, 0.0, 1000.0);
  s.min_edge = parse_double("STRATEGY_MIN_EDGE", s.min_edge, 0.0, 1.0);
  s.min_bet_size_usd =
      parse_double("STRATEGY_MIN_BET_USD", s.min_bet_size_usd, 0.0, 1e9);
  s.max_bet_size_usd =
      parse_double("STRATEGY_MAX_BET_USD", s.max_bet_size_usd, 0.0, 1e9);
  s.fee_rate = parse_double("STRATEGY_FEE_RATE", s.fee_rate, 0.0, 0.1);
  s.max_raw_kelly =
      parse_double("STRATEGY_MAX_RAW_KELLY", s.max_raw_kelly, 0.0, 1.0);
  s.kelly_base_usd =
      parse_double("STRATEGY_KELLY_BASE_USD", s.kelly_base_usd, 0.0, 1e9);

  auto& f = c.filter;
  f.min_volume_usd =
      parse_double("FILTER_MIN_VOLUME_USD", f.min_volume_usd, 0.0, 1e12);
  f.min_ttl_seconds =
      parse_double("FILTER_MIN_TTL_SEC", f.min_ttl_seconds, 0.0, 1e9);
  f.max_ttl_seconds =
      parse_double("FILTER_MAX_TTL_SEC", f.max_ttl_seconds, 0.0, 1e12);
  f.min_yes_price = parse_double("FILTER_MIN_YES", f.min_yes_price, 0.0, 1.0);
  f.max_yes_price = parse_double("FILTER_MAX_YES", f.max_yes_price, 0.0, 1.0);
  f.question_include_any = parse_csv_tokens("FILTER_QUESTION_INCLUDE");
  f.question_exclude_any = parse_csv_tokens("FILTER_QUESTION_EXCLUDE");

  auto& r = c.risk;
  r.max_exposure_per_market_usd = parse_double(
      "RISK_MAX_EXPOSURE_PER_MARKET_USD", r.max_exposure_per_market_usd,
      0.0, 1e9);
  {
    const char* new_name = std::getenv("RISK_MAX_DAILY_NET_LOSS_USD");
    const char* old_name = std::getenv("RISK_MAX_DAILY_LOSS_USD");
    if (new_name && new_name[0]) {
      r.max_daily_net_loss_usd = parse_double("RISK_MAX_DAILY_NET_LOSS_USD",
                                              r.max_daily_net_loss_usd,
                                              0.0, 1e9);
    } else if (old_name && old_name[0]) {
      r.max_daily_net_loss_usd = parse_double(
          "RISK_MAX_DAILY_LOSS_USD", r.max_daily_net_loss_usd, 0.0, 1e9);
      std::fprintf(stderr,
                   "[deprecation] RISK_MAX_DAILY_LOSS_USD is renamed to "
                   "RISK_MAX_DAILY_NET_LOSS_USD (net PnL semantics).\n");
    }
  }
  r.max_daily_trades =
      parse_int("RISK_MAX_DAILY_TRADES", r.max_daily_trades, 0, 1'000'000);
  r.rolling_24h = parse_bool("RISK_DAILY_ROLLING", false);
  c.risk_daily_rolling = r.rolling_24h;

  auto& l = c.llm;
  l.enabled = parse_bool("USE_LLM", true);
  l.local = parse_bool("LOCAL_LLM", false);
  l.url = parse_string("LOCAL_LLM_URL",
                       "http://127.0.0.1:11434/v1/chat/completions");
  l.api_key = parse_string("LOCAL_LLM_API_KEY", "");
  l.model = parse_string("LOCAL_LLM_MODEL", "llama3.2");
  l.buy_memory_enable = parse_bool("LLM_BUY_MEMORY_ENABLE", true);
  l.skip_low_confidence = parse_bool("LLM_SKIP_LOW_CONFIDENCE", true);
  l.buy_memory_path = parse_string("LLM_BUY_MEMORY_PATH", "");
  l.model_shrink_to_market =
      parse_double("MODEL_SHRINK_TO_MARKET", 0.0, 0.0, 1.0);
  l.concurrency = parse_int("LLM_CONCURRENCY", 1, 1, 32);

  auto& o = c.outcomes;
  o.enabled = parse_bool("TRACK_BUY_OUTCOMES", true);
  o.csv_path = parse_string("BUY_OUTCOME_CSV", "buy_outcomes.csv");
  o.pending_path =
      parse_string("BUY_OUTCOME_PENDING_PATH", "buy_outcomes_pending.json");
  o.grace_after_end_sec =
      parse_int("OUTCOME_GRACE_AFTER_END_SEC", 0, 0, 86400 * 365);
  o.abandon_after_sec =
      parse_int("OUTCOME_ABANDON_AFTER_SEC", 864000, 1, 86400 * 365);

  c.prob_cache_ttl_sec =
      parse_int("PROB_CACHE_TTL_SEC", 300, 1, 86400);
  c.poll_interval_sec = parse_int("POLL_INTERVAL_SEC", 10, 1, 3600);
  c.binance_spot_enable = parse_bool("BINANCE_SPOT_ENABLE", true);
  c.filter_show_rejected = parse_bool("FILTER_SHOW_REJECTED", false);
  c.scan_top_buys_per_poll =
      parse_int("SCAN_TOP_BUYS_PER_POLL", 0, 0, 100000);
  c.log_csv_path = parse_string("LOG_CSV_PATH", "bot_signals.csv");
  c.paper_trading = parse_bool("PAPER_TRADING", true);
#ifdef HAVE_FTXUI
  c.embed_tui = parse_bool("BOT_TUI", true);
#else
  c.embed_tui = false;
#endif

  return c;
}

}  // namespace bot::app
