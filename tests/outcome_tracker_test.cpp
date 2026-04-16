// Lightweight round-trip + file-handling tests for BuyOutcomeTracker.
// Atomic-write / corruption-recovery tests appear in Phase 2 once the helper
// lands; for Phase 0 we only verify basic construction and pending-file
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

  // CSV must have a header line.
  std::ifstream f(csv);
  std::string header;
  std::getline(f, header);
  EXPECT_FALSE(header.empty());

  // Cleanup (best-effort).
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

  fs::remove(base + ".csv");
  fs::remove(base + "_pending.json");
  fs::remove(outcome_stats_path_from_csv(base + ".csv"));
}
