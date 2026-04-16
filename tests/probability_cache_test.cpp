#include "probability_cache.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <thread>

TEST(ProbabilityCache, GetMissReturnsNullopt) {
  ProbabilityCache c(60);
  EXPECT_FALSE(c.get("nope").has_value());
}

TEST(ProbabilityCache, SetRejectsOutOfRangeValues) {
  ProbabilityCache c(60);
  EXPECT_FALSE(c.set("m", 0.0));
  EXPECT_FALSE(c.set("m", 1.0));
  EXPECT_FALSE(c.set("m", -0.1));
  EXPECT_FALSE(c.set("m", 1.1));
  EXPECT_FALSE(c.set("m", std::nan("")));
  EXPECT_FALSE(c.set("m", std::numeric_limits<double>::infinity()));
  EXPECT_EQ(c.size(), 0u);
}

TEST(ProbabilityCache, SetAcceptsInteriorValues) {
  ProbabilityCache c(60);
  EXPECT_TRUE(c.set("m", 0.5));
  ASSERT_TRUE(c.get("m").has_value());
  EXPECT_DOUBLE_EQ(*c.get("m"), 0.5);
}

TEST(ProbabilityCache, PurgeExpiredDropsOldEntries) {
  ProbabilityCache c(1);
  EXPECT_TRUE(c.set("a", 0.3));
  std::this_thread::sleep_for(std::chrono::seconds(2));
  c.purge_expired();
  EXPECT_EQ(c.size(), 0u);
  EXPECT_FALSE(c.get("a").has_value());
}

TEST(ProbabilityCache, GetRespectsTtlEvenWithoutPurge) {
  ProbabilityCache c(1);
  c.set("a", 0.3);
  std::this_thread::sleep_for(std::chrono::seconds(2));
  EXPECT_FALSE(c.get("a").has_value());
}
