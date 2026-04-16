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

/** True when the reply is a small-model safety refusal ("I can't help with
 * that request.", "I'm sorry, but I can't provide...", ...). Used to tag the
 * raw text and force CONFIDENCE: Low so the trade is gated. */
bool looks_like_refusal(std::string_view text);

class LLMClient {
 public:
  /** Local OpenAI-compatible chat completions (`POST .../v1/chat/completions`). */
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
  // Cap on generated tokens per completion. Read once from LLM_MAX_TOKENS at
  // construction (default 192). Most replies are bullets + a "P(YES): 0.xx"
  // line. anything past that is wasted latency on local GPUs.
  int max_tokens_ = 192;
  // When true, append a short reminder to the prompt so the model produces a
  // minimal reply (2 bullets each side, no commentary). Read from
  // LLM_TERSE_MODE=1.
  bool terse_mode_ = false;
  CurlHttpClient http_;
};

double extract_probability(const std::string& text, double fallback);
