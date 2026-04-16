// Golden / snapshot tests for the strategy module.
// These tests freeze the CURRENT behavior of `decide()` and `should_query_llm()`
// so Phase 1 can produce a reviewable diff. When the Phase 1 rewrite lands,
// the EV/Kelly expectations will need to be regenerated against the new math.

#include "strategy.hpp"
#include "types.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <ctime>

namespace {

StrategyConfig default_cfg() {
  StrategyConfig c;
  c.kelly_base_usd = 10000.0;
  c.kelly_fraction = 0.25;
  c.min_ev_threshold = 0.05;
  c.min_edge = 0.02;
  c.min_bet_size_usd = 1.0;
  c.max_bet_size_usd = 1000.0;
  c.fee_rate = 0.02;
  c.max_raw_kelly = 0.50;
  return c;
}

}  // namespace

TEST(StrategyGolden, SkipWhenEdgeBelowMin) {
  // p = 0.50 vs price 0.50 → edge = 0.0 < min_edge, SKIP.
  const auto d = decide(0.50, 0.50, default_cfg());
  EXPECT_EQ(d.action, Decision::Action::SKIP);
  EXPECT_DOUBLE_EQ(d.position_size_usd, 0.0);
}

TEST(StrategyGolden, SkipWhenEvBelowThreshold) {
  // p = 0.55 vs price 0.50 (edge 0.05 passes), but per-share EV stays small.
  // Current formula: EV = 0.55*(0.50*0.98) - 0.45*0.50 = 0.2695 - 0.225 = 0.0445
  // Below current 0.05 threshold.
  const auto d = decide(0.55, 0.50, default_cfg());
  EXPECT_EQ(d.action, Decision::Action::SKIP);
  EXPECT_NEAR(d.ev, 0.0445, 1e-9);
}

TEST(StrategyGolden, BuyHighConviction) {
  // Strong edge: p = 0.80 vs price 0.40. Large per-share EV passes all gates.
  const auto d = decide(0.80, 0.40, default_cfg());
  ASSERT_EQ(d.action, Decision::Action::BUY);
  EXPECT_GT(d.position_size_usd, 0.0);
  EXPECT_LE(d.position_size_usd, default_cfg().max_bet_size_usd);
  EXPECT_GT(d.kelly_fraction, 0.0);
  // Golden EV: 0.80*(0.60*0.98) - 0.20*0.40 = 0.4704 - 0.08 = 0.3904.
  EXPECT_NEAR(d.ev, 0.3904, 1e-9);
}

TEST(StrategyGolden, SizeClampedToMaxBet) {
  // With a huge kelly_base, position should cap at max_bet_size_usd.
  auto cfg = default_cfg();
  cfg.kelly_base_usd = 1'000'000.0;
  const auto d = decide(0.90, 0.30, cfg);
  ASSERT_EQ(d.action, Decision::Action::BUY);
  EXPECT_DOUBLE_EQ(d.position_size_usd, cfg.max_bet_size_usd);
}

TEST(StrategyGolden, ClampsInputsToLegalRange) {
  // p > 1 is clamped (current, buggy behavior -- locked in for Phase 0 baseline).
  const auto d = decide(1.50, 0.40, default_cfg());
  ASSERT_EQ(d.action, Decision::Action::BUY);
  // With p clamped to 1.0 the EV should equal win_payout = (1-0.40)*(1-0.02) = 0.588.
  EXPECT_NEAR(d.ev, 0.588, 1e-9);
}

TEST(StrategyGolden, ClampsPriceAwayFromZero) {
  // price below 0.001 -> clamped, avoids division by zero in Kelly `b`.
  const auto d = decide(0.5, 0.0, default_cfg());
  // p - price_clamped = 0.5 - 0.001 = 0.499 > min_edge, so branch past the edge
  // check; EV = 0.5*(0.999*0.98) - 0.5*0.001 = 0.48951 - 0.0005 = 0.48901.
  EXPECT_NEAR(d.ev, 0.48901, 1e-9);
}

TEST(FilterGolden, BlocksBelowMinVolume) {
  MarketSnapshot m;
  m.volume = 100.0;
  m.yes_price = 0.50;
  MarketFilter f;
  f.min_volume_usd = 1000.0;
  f.min_ttl_seconds = 0.0;
  EXPECT_FALSE(should_query_llm(m, f, std::time(nullptr)));
}

TEST(FilterGolden, BlocksOutsidePriceBand) {
  MarketSnapshot m;
  m.volume = 10000.0;
  m.yes_price = 0.01;
  MarketFilter f;
  f.min_volume_usd = 0.0;
  f.min_yes_price = 0.05;
  f.max_yes_price = 0.95;
  f.min_ttl_seconds = 0.0;
  EXPECT_FALSE(should_query_llm(m, f, std::time(nullptr)));
  m.yes_price = 0.99;
  EXPECT_FALSE(should_query_llm(m, f, std::time(nullptr)));
  m.yes_price = 0.50;
  EXPECT_TRUE(should_query_llm(m, f, std::time(nullptr)));
}

TEST(FilterGolden, IncludeExcludeSubstrings) {
  MarketSnapshot m;
  m.volume = 10000.0;
  m.yes_price = 0.50;
  m.question = "Will BTC close above 70k this Friday?";
  MarketFilter f;
  f.min_volume_usd = 0.0;
  f.min_ttl_seconds = 0.0;
  f.min_yes_price = 0.0;
  f.max_yes_price = 1.0;
  f.question_include_any = {"bitcoin", "btc"};
  f.question_exclude_any = {"2028 election"};
  EXPECT_TRUE(should_query_llm(m, f, std::time(nullptr)));

  m.question = "2024 presidential race: Biden wins?";
  EXPECT_FALSE(should_query_llm(m, f, std::time(nullptr)));
}
