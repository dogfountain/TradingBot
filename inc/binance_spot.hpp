#pragma once

#include "curl_http_client.hpp"

#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

/** Binance public /api/v3/ticker/24hr (no API key). */
struct SpotPriceContext {
  bool has_data = false;
  std::string symbol;
  double last_price_usdt = 0.0;
  double change_24h_pct = 0.0;
  double quote_volume_24h_usdt = 0.0;
};

/** Map Polymarket question text to e.g. BTCUSDT (first keyword match). */
std::optional<std::string> binance_usdt_symbol_from_question(
    std::string_view question);

SpotPriceContext fetch_binance_spot_24h(const std::string& symbol,
                                        CurlHttpClient& http);

/** Lightweight GET /api/v3/ping; throws on transport/HTTP error. */
void binance_ping_api(CurlHttpClient& http);

/**
 * Thread-safe cache of the latest fetched spot context per symbol. Owns the
 * mutex so multiple threads (worker, TUI) can read/write safely; prior API
 * passed a bare unordered_map by reference which was racy.
 */
class SpotPriceCache {
 public:
  /** Return a cached entry if present; otherwise std::nullopt. */
  std::optional<SpotPriceContext> get(const std::string& symbol) const;
  /** Insert/overwrite a cache entry. */
  void put(const std::string& symbol, const SpotPriceContext& ctx);
  /** Drop all entries (used at end of each poll cycle). */
  void clear();

 private:
  mutable std::mutex mu_;
  std::unordered_map<std::string, SpotPriceContext> entries_;
};

/** One fetch per symbol per poll; uses a thread-safe cache. */
SpotPriceContext spot_for_question(const std::string& question,
                                   SpotPriceCache& cache, CurlHttpClient& http,
                                   bool enable_binance);
