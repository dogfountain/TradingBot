#pragma once

#include "binance_spot.hpp"
#include "curl_http_client.hpp"
#include "types.hpp"

#include <ctime>
#include <string>

enum class LlmProvider { Anthropic, OpenAI };

/** Parsed YES probability and raw assistant text (e.g. Ollama reply). */
struct LlmEstimate {
  double p = 0.0;
  std::string raw;
};

class LLMClient {
 public:
  /** For OpenAI-compatible endpoints, `openai_model` is the JSON `model` field
   *  (e.g. gpt-4o-mini or a local name like llama3.2). */
  LLMClient(std::string api_key, std::string base_url, LlmProvider provider,
            std::string openai_model = "gpt-4o-mini");

  /** Uses full market snapshot + wall time (UTC) + optional Binance spot. */
  LlmEstimate estimate_probability(
      const MarketSnapshot& market, std::time_t now_utc,
      const SpotPriceContext& spot = SpotPriceContext{});

 private:
  std::string api_key_;
  std::string base_url_;
  LlmProvider provider_;
  std::string openai_model_;
  CurlHttpClient http_;
};

double extract_probability(const std::string& text, double fallback);
