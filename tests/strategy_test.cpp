// Phase-1 strategy tests. The Phase-0 golden file used per-share EV with a
// fee-on-winning-leg-only model; Phase 1 switches to per-$1-staked EV with
// fees on both legs. This rewrite is the "diff report" the plan gated on.
//
// Formulas (per $1 of intended stake, YES at `price`, fee `f`):
//   net_win_per_$  = (1 - f)/price - (1 + f)
//   net_loss_per_$ = (1 + f)
//   ev_per_$       = p * (1 - f)/price - (1 + f)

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
  c.min_ev_threshold = 0.02;  // matches new default
  c.min_edge = 0.02;
  c.min_bet_size_usd = 1.0;
  c.max_bet_size_usd = 1000.0;
  c.fee_rate = 0.02;
  c.max_raw_kelly = 0.50;
  return c;
}

}  // namespace

TEST(StrategyMath, SkipWhenEdgeBelowMin) {
  // p == price: edge = 0 < min_edge, SKIP with BelowMinEdge.
  const auto d = decide(0.50, 0.50, default_cfg());
  EXPECT_EQ(d.action, Decision::Action::SKIP);
  EXPECT_EQ(d.reason, Decision::Reason::BelowMinEdge);
  EXPECT_DOUBLE_EQ(d.position_size_usd, 0.0);
}

TEST(StrategyMath, EvPerDollarFormulaIsExact) {
  // p=0.55, price=0.50, fee=0.02 -> ev = 0.55*0.98/0.50 - 1.02 = 0.058.
  auto cfg = default_cfg();
  cfg.min_edge = 0.0;  // isolate EV check
  const auto d = decide(0.55, 0.50, cfg);
  EXPECT_NEAR(d.ev, 0.058, 1e-12);
}

TEST(StrategyMath, BelowMinEvStillLogsEv) {
  auto cfg = default_cfg();
  cfg.min_ev_threshold = 0.10;  // force reject
  cfg.min_edge = 0.0;
  const auto d = decide(0.55, 0.50, cfg);
  EXPECT_EQ(d.action, Decision::Action::SKIP);
  EXPECT_EQ(d.reason, Decision::Reason::BelowMinEv);
  EXPECT_NEAR(d.ev, 0.058, 1e-12);
}

TEST(StrategyMath, BuyHighConviction) {
  // p=0.80, price=0.40, fee=0.02:
  //   ev = 0.80*0.98/0.40 - 1.02 = 1.96 - 1.02 = 0.94 per $1.
  const auto d = decide(0.80, 0.40, default_cfg());
  ASSERT_EQ(d.action, Decision::Action::BUY);
  EXPECT_EQ(d.reason, Decision::Reason::Ok);
  EXPECT_NEAR(d.ev, 0.94, 1e-12);
  EXPECT_GT(d.position_size_usd, 0.0);
  EXPECT_LE(d.position_size_usd, default_cfg().max_bet_size_usd);
  EXPECT_GT(d.raw_kelly, 0.0);
  EXPECT_GT(d.kelly_fraction, 0.0);
  EXPECT_LE(d.kelly_fraction, d.raw_kelly);
}

TEST(StrategyMath, SizeClampedToMaxBet) {
  auto cfg = default_cfg();
  cfg.kelly_base_usd = 1'000'000.0;
  const auto d = decide(0.90, 0.30, cfg);
  ASSERT_EQ(d.action, Decision::Action::BUY);
  EXPECT_DOUBLE_EQ(d.position_size_usd, cfg.max_bet_size_usd);
}

TEST(StrategyMath, RawKellyCappedByConfig) {
  auto cfg = default_cfg();
  cfg.max_raw_kelly = 0.05;
  const auto d = decide(0.95, 0.10, cfg);
  ASSERT_EQ(d.action, Decision::Action::BUY);
  EXPECT_DOUBLE_EQ(d.raw_kelly, 0.05);
}

TEST(StrategyMath, InvalidProbabilityRejected) {
  const auto low  = decide(0.0, 0.50, default_cfg());
  const auto high = decide(1.0, 0.50, default_cfg());
  const auto nan  = decide(std::nan(""), 0.50, default_cfg());
  EXPECT_EQ(low.reason,  Decision::Reason::InvalidProb);
  EXPECT_EQ(high.reason, Decision::Reason::InvalidProb);
  EXPECT_EQ(nan.reason,  Decision::Reason::InvalidProb);
}

TEST(StrategyMath, InvalidPriceRejected) {
  const auto zero = decide(0.5, 0.0, default_cfg());
  const auto one  = decide(0.5, 1.0, default_cfg());
  const auto neg  = decide(0.5, -1.0, default_cfg());
  EXPECT_EQ(zero.reason, Decision::Reason::InvalidPrice);
  EXPECT_EQ(one.reason,  Decision::Reason::InvalidPrice);
  EXPECT_EQ(neg.reason,  Decision::Reason::InvalidPrice);
}

TEST(StrategyMath, InvalidFeeRejected) {
  auto cfg = default_cfg();
  cfg.fee_rate = -0.01;
  const auto d = decide(0.55, 0.50, cfg);
  EXPECT_EQ(d.reason, Decision::Reason::InvalidFee);
}

TEST(StrategyMath, InvalidConfigRejected) {
  auto cfg = default_cfg();
  cfg.max_bet_size_usd = -1.0;
  const auto d = decide(0.55, 0.50, cfg);
  EXPECT_EQ(d.reason, Decision::Reason::InvalidConfig);
}

TEST(StrategyMath, ZeroFeeReproducesSimpleOdds) {
  // With no fee, ev = (p - price)/price and Kelly b = (1-price)/price.
  auto cfg = default_cfg();
  cfg.fee_rate = 0.0;
  cfg.min_edge = 0.0;
  const auto d = decide(0.7, 0.5, cfg);
  EXPECT_NEAR(d.ev, 0.4, 1e-12);           // 0.7/0.5 - 1 = 0.4
  // Kelly: b = 1; f* = (0.7*1 - 0.3)/1 = 0.4
  EXPECT_NEAR(d.raw_kelly, 0.4, 1e-12);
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
