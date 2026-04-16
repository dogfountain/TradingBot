#pragma once

#include "curl_http_client.hpp"
#include "polymarket_builder_auth.hpp"
#include "strategy.hpp"
#include "types.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

/** Single-market fetch for resolution checks (Gamma GET /markets/{id}). */
struct MarketResolution {
  bool found = false;
  bool closed = false;
  /** Index into outcomePrices/outcomes that resolved (~1). Empty if not final. */
  std::optional<int> winning_outcome_index;
  std::string winning_label;
};

class PolymarketClient {
 public:
  explicit PolymarketClient(std::string base_url,
                            std::string_view api_key = "",
                            std::optional<PolymarketBuilderCreds> builder = std::nullopt,
                            bool use_builder_auth = true, int markets_limit = 200,
                            int markets_pages = 1);

  std::vector<MarketSnapshot> get_active_markets(
      const MarketFilter& filter) const;

  /** Fetch one market. parse resolution when closed (outcomePrices 0/1). */
  std::optional<MarketResolution> get_market_resolution(
      const std::string& market_id) const;

 private:
  std::string base_url_;
  std::string api_key_;
  std::optional<PolymarketBuilderCreds> builder_;
  bool use_builder_auth_;
  int markets_limit_ = 200;
  int markets_pages_ = 1;
  mutable CurlHttpClient http_;
};
