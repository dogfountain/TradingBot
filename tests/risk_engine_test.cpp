// Golden tests for the current RiskEngine behavior.
// Phase 1 changes semantics (net-PnL daily loss, UTC rollover); this file
// currently encodes the *old* rolling-24h / losses-only model so we have an
// explicit diff to review.

#include "risk_engine.hpp"
#include "types.hpp"

#include <gtest/gtest.h>

namespace {

Decision make_buy(double size_usd) {
  Decision d;
  d.action = Decision::Action::BUY;
  d.position_size_usd = size_usd;
  d.ev = 0.1;
  return d;
}

RiskConfig default_cfg() {
  RiskConfig c;
  c.max_exposure_per_market_usd = 1000.0;
  c.max_daily_loss_usd = 200.0;
  c.max_daily_trades = 3;
  return c;
}

}  // namespace

TEST(RiskGolden, DeniesDuplicateMarket) {
  RiskEngine r(default_cfg());
  EXPECT_TRUE(r.can_execute("m1", make_buy(100.0)));
  r.record_trade("m1", make_buy(100.0), 0.0);
  EXPECT_FALSE(r.can_execute("m1", make_buy(100.0)));
}

TEST(RiskGolden, DeniesAboveMaxExposure) {
  RiskEngine r(default_cfg());
  EXPECT_FALSE(r.can_execute("m1", make_buy(1500.0)));
  EXPECT_TRUE(r.can_execute("m1", make_buy(1000.0)));  // equality allowed
}

TEST(RiskGolden, CountsDailyTrades) {
  RiskEngine r(default_cfg());
  r.record_trade("m1", make_buy(100.0), 0.0);
  r.record_trade("m2", make_buy(100.0), 0.0);
  r.record_trade("m3", make_buy(100.0), 0.0);
  EXPECT_FALSE(r.can_execute("m4", make_buy(100.0)));
}

TEST(RiskGolden, DailyLossAccumulatesOnlyLosses) {
  // Current (buggy) behavior: wins don't reduce the counter.
  RiskConfig c = default_cfg();
  c.max_daily_loss_usd = 50.0;
  RiskEngine r(c);
  r.record_trade("m1", make_buy(100.0), 0.0);
  r.record_settlement("m1", -30.0);   // 30 losses
  r.record_trade("m2", make_buy(100.0), 0.0);
  r.record_settlement("m2",  50.0);   // wins ignored
  EXPECT_TRUE(r.can_execute("m3", make_buy(50.0)));
  r.record_trade("m3", make_buy(100.0), 0.0);
  r.record_settlement("m3", -40.0);   // cumulative 70 >= 50
  EXPECT_FALSE(r.can_execute("m4", make_buy(50.0)));
}

TEST(RiskGolden, SettlementClearsOpenMarket) {
  RiskEngine r(default_cfg());
  r.record_trade("m1", make_buy(100.0), 0.0);
  EXPECT_FALSE(r.can_execute("m1", make_buy(100.0)));
  r.record_settlement("m1", 10.0);
  EXPECT_TRUE(r.can_execute("m1", make_buy(100.0)));
}
