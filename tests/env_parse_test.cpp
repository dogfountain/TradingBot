// Placeholder tests for the strict env parser introduced in Phase 4.
// Today main.cpp parses with std::atoi / std::strtod directly; the helpers
// below test the contract the new parser is expected to honor. Tests that
// depend on the new symbols are guarded by BOT_HAS_STRICT_ENV so Phase 0
// compiles cleanly before the parser exists.

#include <gtest/gtest.h>

#if __has_include("app/env_parse.hpp")
#include "app/env_parse.hpp"
#define BOT_HAS_STRICT_ENV 1
#endif

TEST(EnvParsePlaceholder, CompilesWithoutStrictHelpers) {
  // Until Phase 4 lands, this test exists only to keep the test binary linked.
  EXPECT_TRUE(true);
}

#ifdef BOT_HAS_STRICT_ENV
TEST(EnvParseStrict, RejectsGarbageInteger) {
  setenv("BOT_TEST_INT", "not-a-number", 1);
  EXPECT_THROW(bot::app::parse_int("BOT_TEST_INT", 1, 0, 100),
               std::invalid_argument);
  unsetenv("BOT_TEST_INT");
}

TEST(EnvParseStrict, RejectsOutOfRange) {
  setenv("BOT_TEST_INT", "999", 1);
  EXPECT_THROW(bot::app::parse_int("BOT_TEST_INT", 1, 0, 100),
               std::out_of_range);
  unsetenv("BOT_TEST_INT");
}

TEST(EnvParseStrict, RejectsNanAndInfForDoubles) {
  setenv("BOT_TEST_D", "nan", 1);
  EXPECT_THROW(bot::app::parse_double("BOT_TEST_D", 0.0, 0.0, 1.0),
               std::invalid_argument);
  setenv("BOT_TEST_D", "inf", 1);
  EXPECT_THROW(bot::app::parse_double("BOT_TEST_D", 0.0, 0.0, 1.0),
               std::invalid_argument);
  unsetenv("BOT_TEST_D");
}

TEST(EnvParseStrict, BooleanAcceptsCommonForms) {
  setenv("BOT_TEST_B", "true", 1);
  EXPECT_TRUE(bot::app::parse_bool("BOT_TEST_B", false));
  setenv("BOT_TEST_B", "no", 1);
  EXPECT_FALSE(bot::app::parse_bool("BOT_TEST_B", true));
  setenv("BOT_TEST_B", "typo", 1);
  EXPECT_THROW(bot::app::parse_bool("BOT_TEST_B", false),
               std::invalid_argument);
  unsetenv("BOT_TEST_B");
}
#endif
