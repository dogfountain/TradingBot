#pragma once

#include "binance_spot.hpp"
#include "curl_http_client.hpp"
#include "types.hpp"

#include <ctime>
#include <string>
#include <string_view>

/** How well-calibrated the model believes its P(YES) is (prompt asks for one word). */
enum class LlmConfidence : std::uint8_t { Unknown, Low, Medium, High };

/** Parsed YES probability, raw reply, and optional confidence. */
struct LlmEstimate {
  double p = 0.0;
  std::string raw;
  LlmConfidence confidence = LlmConfidence::Unknown;
};

LlmConfidence extract_confidence(std::string_view text);

class LLMClient {
 public:
  /** Local OpenAI-compatible chat completions (`POST …/v1/chat/completions`). */
  LLMClient(std::string api_key, std::string chat_completions_url,
            std::string model_id = "llama3.2");

  /**
   * Uses full market snapshot + wall time (UTC) + optional Binance spot.
   * Optional `buy_memory`: past resolved BUYs (reasoning vs outcome), prepended
   * to the user message when non-empty.
   */
  LlmEstimate estimate_probability(
      const MarketSnapshot& market, std::time_t now_utc,
      const SpotPriceContext& spot = SpotPriceContext{},
      const std::string& buy_memory = {});

 private:
  std::string api_key_;
  std::string base_url_;
  std::string model_id_;
  CurlHttpClient http_;
};

double extract_probability(const std::string& text, double fallback);
