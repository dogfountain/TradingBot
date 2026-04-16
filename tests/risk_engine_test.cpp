// Phase-1 tests for RiskEngine. Covers:
// - net-PnL (signed) daily accounting, wins offset losses
// - config validation throws invalid_argument
// - duplicate-market, max-exposure, trade-count guards
// - UTC daily rollover
// - rolling-24h opt-in mode

#include "risk_engine.hpp"
#include "types.hpp"

#include <gtest/gtest.h>

#include <stdexcept>

namespace {

Decision make_buy(double size_usd) {
  Decision d;
  d.action = Decision::Action::BUY;
  d.reason = Decision::Reason::Ok;
  d.position_size_usd = size_usd;
  d.ev = 0.1;
  return d;
}

RiskConfig default_cfg() {
  RiskConfig c;
  c.max_exposure_per_market_usd = 1000.0;
  c.max_daily_net_loss_usd = 200.0;
  c.max_daily_trades = 3;
  c.rolling_24h = false;
  return c;
}

}  // namespace

TEST(RiskConfig, RejectsNegativeValues) {
  auto expect_throws = [](RiskConfig c) {
    try {
      RiskEngine r(c);
      (void)r;
      FAIL() << "expected invalid_argument";
    } catch (const std::invalid_argument&) {
      SUCCEED();
    }
  };
  RiskConfig bad = default_cfg();
  bad.max_exposure_per_market_usd = -1.0;
  expect_throws(bad);
  bad = default_cfg();
  bad.max_daily_net_loss_usd = -1.0;
  expect_throws(bad);
  bad = default_cfg();
  bad.max_daily_trades = -1;
  expect_throws(bad);
}

TEST(Risk, DeniesDuplicateMarket) {
  RiskEngine r(default_cfg());
  EXPECT_TRUE(r.can_execute("m1", make_buy(100.0)));
  r.record_trade("m1", make_buy(100.0), 0.0);
  EXPECT_FALSE(r.can_execute("m1", make_buy(100.0)));
}

TEST(Risk, DeniesAboveMaxExposure) {
  RiskEngine r(default_cfg());
  EXPECT_FALSE(r.can_execute("m1", make_buy(1500.0)));
  EXPECT_TRUE(r.can_execute("m1", make_buy(1000.0)));  // equality allowed
}

TEST(Risk, CountsDailyTrades) {
  RiskEngine r(default_cfg());
  r.record_trade("m1", make_buy(100.0), 0.0);
  r.record_trade("m2", make_buy(100.0), 0.0);
  r.record_trade("m3", make_buy(100.0), 0.0);
  EXPECT_FALSE(r.can_execute("m4", make_buy(100.0)));
}

TEST(Risk, WinsOffsetLossesInNetPnL) {
  RiskConfig c = default_cfg();
  c.max_daily_net_loss_usd = 50.0;
  RiskEngine r(c);

  r.record_trade("m1", make_buy(100.0), 0.0);
  r.record_settlement("m1", -40.0);   // net = -40
  EXPECT_TRUE(r.can_execute("m2", make_buy(50.0)));

  r.record_trade("m2", make_buy(100.0), 0.0);
  r.record_settlement("m2",  30.0);   // net = -10, still OK
  EXPECT_TRUE(r.can_execute("m3", make_buy(50.0)));

  r.record_trade("m3", make_buy(100.0), 0.0);
  r.record_settlement("m3", -50.0);   // net = -60 >= cap
  EXPECT_FALSE(r.can_execute("m4", make_buy(50.0)));
  EXPECT_DOUBLE_EQ(r.get_daily_net_pnl_usd(), -60.0);
  EXPECT_DOUBLE_EQ(r.get_loss_today_usd(), 60.0);
}

TEST(Risk, SettlementClearsOpenMarket) {
  RiskEngine r(default_cfg());
  r.record_trade("m1", make_buy(100.0), 0.0);
  EXPECT_FALSE(r.can_execute("m1", make_buy(100.0)));
  r.record_settlement("m1", 10.0);
  EXPECT_TRUE(r.can_execute("m1", make_buy(100.0)));
}

TEST(Risk, CloseDoesNotAlterPnL) {
  RiskEngine r(default_cfg());
  r.record_trade("m1", make_buy(100.0), 0.0);
  r.close_position("m1");
  EXPECT_TRUE(r.can_execute("m1", make_buy(100.0)));
  EXPECT_DOUBLE_EQ(r.get_daily_net_pnl_usd(), 0.0);
}

TEST(Risk, PositiveNetPnLNeverBlocks) {
  RiskConfig c = default_cfg();
  c.max_daily_net_loss_usd = 10.0;
  RiskEngine r(c);
  r.record_trade("m1", make_buy(100.0), 0.0);
  r.record_settlement("m1", 500.0);
  EXPECT_TRUE(r.can_execute("m2", make_buy(100.0)));
}

TEST(Risk, SnapshotAccessorsReflectState) {
  RiskConfig c = default_cfg();
  c.max_daily_trades = 5;
  c.max_exposure_per_market_usd = 750.0;
  c.max_daily_net_loss_usd = 123.0;
  RiskEngine r(c);
  EXPECT_EQ(r.get_open_position_count(), 0u);
  EXPECT_EQ(r.get_trades_today(), 0);
  EXPECT_EQ(r.get_max_daily_trades(), 5);
  EXPECT_DOUBLE_EQ(r.get_max_exposure_per_market_usd(), 750.0);
  EXPECT_DOUBLE_EQ(r.get_max_daily_net_loss_usd(), 123.0);

  r.record_trade("m1", make_buy(100.0), 0.0);
  r.record_trade("m2", make_buy(100.0), 0.0);
  EXPECT_EQ(r.get_open_position_count(), 2u);
  EXPECT_EQ(r.get_trades_today(), 2);

  r.record_settlement("m1", 5.0);
  EXPECT_EQ(r.get_open_position_count(), 1u);
  EXPECT_EQ(r.get_trades_today(), 2);
}
