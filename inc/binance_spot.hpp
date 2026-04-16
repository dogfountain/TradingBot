#pragma once

#include "curl_http_client.hpp"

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

/** One fetch per symbol per poll; uses cache_by_symbol. */
SpotPriceContext spot_for_question(
    const std::string& question,
    std::unordered_map<std::string, SpotPriceContext>& cache_by_symbol,
    CurlHttpClient& http, bool enable_binance);
