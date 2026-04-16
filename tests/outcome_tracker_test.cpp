// Lightweight round-trip + file-handling tests for BuyOutcomeTracker.
// Atomic-write / corruption-recovery tests appear in Phase 2 once the helper
// lands. for Phase 0 we only verify basic construction and pending-file
// creation so the test harness is wired end to end.

#include "outcome_tracker.hpp"
#include "risk_engine.hpp"
#include "strategy.hpp"
#include "types.hpp"

#include <gtest/gtest.h>

#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

fs::path tmp_dir() {
  auto base = fs::temp_directory_path() / "tradingbot_otest";
  fs::create_directories(base);
  return base;
}

std::string unique_prefix(const std::string& name) {
  static std::atomic<int> counter{0};
  return (tmp_dir() /
          (name + "_" + std::to_string(++counter) + "_" +
           std::to_string(::getpid())))
      .string();
}

}  // namespace

TEST(OutcomeTrackerBasic, ConstructorCreatesCsvAndPendingFiles) {
  const auto base = unique_prefix("ctor");
  const std::string csv = base + ".csv";
  const std::string pending = base + "_pending.json";

  BuyOutcomeTracker t(csv, pending, 60, 60 * 60 * 24, nullptr);

  EXPECT_TRUE(fs::exists(csv));
  EXPECT_TRUE(fs::exists(pending));

  std::ifstream f(csv);
  std::string header;
  std::getline(f, header);
  EXPECT_FALSE(header.empty());

  fs::remove(csv);
  fs::remove(pending);
  fs::remove(outcome_stats_path_from_csv(csv));
}

TEST(OutcomeTrackerBasic, HudSnapshotIsZeroForFreshTracker) {
  const auto base = unique_prefix("hud");
  BuyOutcomeTracker t(base + ".csv", base + "_pending.json", 60, 86400,
                      nullptr);
  const auto s = t.hud_snapshot();
  EXPECT_EQ(s.wins, 0);
  EXPECT_EQ(s.resolved, 0);
  EXPECT_EQ(s.pending, 0);
  EXPECT_DOUBLE_EQ(s.total_pnl_usd, 0.0);
  EXPECT_EQ(s.last_resolved_at, 0);
  EXPECT_TRUE(t.pending_snapshot(8).empty());

  fs::remove(base + ".csv");
  fs::remove(base + "_pending.json");
  fs::remove(outcome_stats_path_from_csv(base + ".csv"));
}

TEST(OutcomeTrackerBasic, RecordBuyPopulatesPendingSnapshot) {
  const auto base = unique_prefix("pendsnap");
  const std::string csv = base + ".csv";
  const std::string pending = base + "_pending.json";

  BuyOutcomeTracker t(csv, pending, 0, 86400, nullptr);
  MarketSnapshot m;
  m.id = "abc-123";
  m.question = "Will it rain tomorrow?";
  m.expires_at = static_cast<std::time_t>(std::time(nullptr)) + 600;

  Decision d;
  d.action = Decision::Action::BUY;
  d.reason = Decision::Reason::Ok;
  d.position_size_usd = 12.5;
  d.timestamp = std::time(nullptr);
  t.record_buy(m, d, /*yes_price=*/0.42, "(thought)");

  const auto h = t.hud_snapshot();
  EXPECT_EQ(h.pending, 1);

  const auto rows = t.pending_snapshot(8);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].market_id, "abc-123");
  EXPECT_EQ(rows[0].question, "Will it rain tomorrow?");
  EXPECT_DOUBLE_EQ(rows[0].entry_yes_price, 0.42);
  EXPECT_DOUBLE_EQ(rows[0].entry_stake_usd, 12.5);
  EXPECT_GT(rows[0].expires_at, 0);

  // Deduplicate: re-recording the same market_id must not double the queue.
  t.record_buy(m, d, 0.42, "(thought)");
  EXPECT_EQ(t.hud_snapshot().pending, 1);

  fs::remove(csv);
  fs::remove(pending);
  fs::remove(outcome_stats_path_from_csv(csv));
}

TEST(OutcomeTrackerBasic, StatsJsonPersistsTotalPnlAcrossInstances) {
  const auto base = unique_prefix("pnlpersist");
  const std::string csv = base + ".csv";
  const std::string pending = base + "_pending.json";
  const std::string stats = outcome_stats_path_from_csv(csv);

  // Hand-craft a schema-2 stats.json: a future read should pick up the
  // total_pnl_usd value even when there is no CSV history to recompute from.
  {
    std::ofstream o(stats);
    o << R"({"schema":2,"wins":2,"resolved":3,"recent_win_flags":[1,0,1],)"
      << R"("total_pnl_usd":7.25,"last_question":"Q?","last_won":true,)"
      << R"("last_pnl_usd":3.10,"last_resolved_at":1000})";
  }
  BuyOutcomeTracker t(csv, pending, 0, 86400, nullptr);
  const auto s = t.hud_snapshot();
  EXPECT_EQ(s.wins, 2);
  EXPECT_EQ(s.resolved, 3);
  EXPECT_DOUBLE_EQ(s.total_pnl_usd, 7.25);
  EXPECT_EQ(s.last_question, "Q?");
  EXPECT_TRUE(s.last_won);
  EXPECT_DOUBLE_EQ(s.last_pnl_usd, 3.10);
  EXPECT_EQ(s.last_resolved_at, 1000);

  fs::remove(csv);
  fs::remove(pending);
  fs::remove(stats);
}
