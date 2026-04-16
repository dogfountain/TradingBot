#include "binance_spot.hpp"

#include "util/warn_once.hpp"

#include <nlohmann/json.hpp>

#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

double parse_json_double(const nlohmann::json& j, const char* key, double dflt) {
  if (!j.contains(key)) return dflt;
  if (j[key].is_number()) return j[key].get<double>();
  if (j[key].is_string()) {
    try {
      return std::stod(j[key].get<std::string>());
    } catch (...) {
    }
  }
  return dflt;
}

}  // namespace

std::optional<std::string> binance_usdt_symbol_from_question(
    std::string_view question) {
  std::string lower;
  lower.reserve(question.size());
  for (char c : question) {
    if (c >= 'A' && c <= 'Z')
      lower += static_cast<char>(c - 'A' + 'a');
    else
      lower += c;
  }
  static const struct {
    const char* needle;
    const char* symbol;
  } k_map[] = {
      {"bitcoin", "BTCUSDT"}, {"btc", "BTCUSDT"},
      {"ethereum", "ETHUSDT"}, {"eth", "ETHUSDT"},
      {"solana", "SOLUSDT"}, {"sol", "SOLUSDT"},
      {"dogecoin", "DOGEUSDT"}, {"doge", "DOGEUSDT"},
      {"bnb", "BNBUSDT"},
      {"hyperliquid", "HYPEUSDT"}, {"hype", "HYPEUSDT"},
      {"ripple", "XRPUSDT"}, {"xrp", "XRPUSDT"},
      {"cardano", "ADAUSDT"}, {"ada", "ADAUSDT"},
      {"avalanche", "AVAXUSDT"}, {"avax", "AVAXUSDT"},
      {"polygon", "MATICUSDT"}, {"matic", "MATICUSDT"},
      {"chainlink", "LINKUSDT"}, {"link", "LINKUSDT"},
  };
  for (const auto& e : k_map) {
    if (lower.find(e.needle) != std::string::npos)
      return std::string(e.symbol);
  }
  return std::nullopt;
}

void binance_ping_api(CurlHttpClient& http) {
  static const char* k_url = "https://api.binance.com/api/v3/ping";
  std::vector<std::pair<std::string, std::string>> headers;
  headers.emplace_back("Accept", "application/json");
  headers.emplace_back("User-Agent", "PolymarketTradingBot/1.0 (binance ping)");
  http.get(k_url, headers);
}

SpotPriceContext fetch_binance_spot_24h(const std::string& symbol,
                                      CurlHttpClient& http) {
  SpotPriceContext out;
  out.symbol = symbol;
  std::string url =
      "https://api.binance.com/api/v3/ticker/24hr?symbol=" + symbol;
  std::vector<std::pair<std::string, std::string>> headers;
  headers.emplace_back("Accept", "application/json");
  headers.emplace_back("User-Agent", "PolymarketTradingBot/1.0 (binance spot)");
  try {
    const std::string raw = http_get_with_retry(http, url, headers);
    nlohmann::json j = nlohmann::json::parse(raw, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
      bot::util::warn_once("binance",
                           "spot ticker response was not valid JSON", symbol);
      return out;
    }
    out.last_price_usdt = parse_json_double(j, "lastPrice", 0.0);
    out.change_24h_pct = parse_json_double(j, "priceChangePercent", 0.0);
    out.quote_volume_24h_usdt = parse_json_double(j, "quoteVolume", 0.0);
    if (out.last_price_usdt > 0.0) out.has_data = true;
  } catch (const std::exception& e) {
    bot::util::warn_once("binance",
                         std::string("spot ticker fetch failed: ") + e.what(),
                         symbol);
  }
  return out;
}

std::optional<SpotPriceContext> SpotPriceCache::get(
    const std::string& symbol) const {
  std::lock_guard<std::mutex> lk(mu_);
  const auto it = entries_.find(symbol);
  if (it == entries_.end()) return std::nullopt;
  return it->second;
}

void SpotPriceCache::put(const std::string& symbol,
                         const SpotPriceContext& ctx) {
  std::lock_guard<std::mutex> lk(mu_);
  entries_[symbol] = ctx;
}

void SpotPriceCache::clear() {
  std::lock_guard<std::mutex> lk(mu_);
  entries_.clear();
}

SpotPriceContext spot_for_question(const std::string& question,
                                   SpotPriceCache& cache, CurlHttpClient& http,
                                   bool enable_binance) {
  if (!enable_binance) return {};
  const auto sym = binance_usdt_symbol_from_question(question);
  if (!sym.has_value()) return {};
  if (auto hit = cache.get(*sym); hit.has_value()) return *hit;
  SpotPriceContext ctx = fetch_binance_spot_24h(*sym, http);
  cache.put(*sym, ctx);
  return ctx;
}
