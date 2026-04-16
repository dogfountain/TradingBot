#include "llm_client.hpp"

#include <gtest/gtest.h>

TEST(LlmRefusal, FlagsCommonLlamaRefusalPhrasings) {
  EXPECT_TRUE(looks_like_refusal("I can't help with that request."));
  EXPECT_TRUE(looks_like_refusal(
      "I can't provide financial advice. However, here are some general …"));
  EXPECT_TRUE(looks_like_refusal(
      "I'm sorry, but I can't assist with predicting prices."));
  EXPECT_TRUE(looks_like_refusal(
      "I cannot offer trading recommendations, but I can discuss …"));
  EXPECT_TRUE(looks_like_refusal(
      "As an AI, I'm not able to give you specific buy/sell guidance."));
}

TEST(LlmRefusal, AcceptsRealAnswers) {
  EXPECT_FALSE(looks_like_refusal(
      "FOR_YES:\n- BTC up 1.4% in 5m\n\nP(YES): 0.61"));
  EXPECT_FALSE(looks_like_refusal("CONFIDENCE: low\nP(YES): 0.50"));
  EXPECT_FALSE(looks_like_refusal("0.42"));
  EXPECT_FALSE(looks_like_refusal(""));
}
