#include "app/config.hpp"

#include <gtest/gtest.h>

#include <cstdlib>

namespace {

struct EnvGuard {
  const char* key;
  bool had_prev = false;
  std::string prev;
  EnvGuard(const char* k, const char* v) : key(k) {
    if (const char* p = std::getenv(k); p) {
      had_prev = true;
      prev = p;
    }
    setenv(k, v, 1);
  }
  ~EnvGuard() {
    if (had_prev)
      setenv(key, prev.c_str(), 1);
    else
      unsetenv(key);
  }
};

}  // namespace

TEST(EnvParseStrict, RejectsGarbageInteger) {
  EnvGuard g("BOT_TEST_INT", "not-a-number");
  EXPECT_THROW(bot::app::parse_int("BOT_TEST_INT", 1, 0, 100),
               bot::app::ConfigError);
}

TEST(EnvParseStrict, RejectsOutOfRange) {
  EnvGuard g("BOT_TEST_INT", "999");
  EXPECT_THROW(bot::app::parse_int("BOT_TEST_INT", 1, 0, 100),
               bot::app::ConfigError);
}

TEST(EnvParseStrict, AcceptsValidInteger) {
  EnvGuard g("BOT_TEST_INT", "42");
  EXPECT_EQ(bot::app::parse_int("BOT_TEST_INT", 1, 0, 100), 42);
}

TEST(EnvParseStrict, MissingReturnsDefault) {
  unsetenv("BOT_TEST_MISSING_KEY");
  EXPECT_EQ(bot::app::parse_int("BOT_TEST_MISSING_KEY", 7, 0, 100), 7);
  EXPECT_DOUBLE_EQ(bot::app::parse_double("BOT_TEST_MISSING_KEY", 3.14, 0, 10),
                   3.14);
  EXPECT_TRUE(bot::app::parse_bool("BOT_TEST_MISSING_KEY", true));
}

TEST(EnvParseStrict, RejectsNanAndInfForDoubles) {
  {
    EnvGuard g("BOT_TEST_D", "nan");
    EXPECT_THROW(bot::app::parse_double("BOT_TEST_D", 0.0, 0.0, 1.0),
                 bot::app::ConfigError);
  }
  {
    EnvGuard g("BOT_TEST_D", "inf");
    EXPECT_THROW(bot::app::parse_double("BOT_TEST_D", 0.0, 0.0, 1.0),
                 bot::app::ConfigError);
  }
}

TEST(EnvParseStrict, RejectsDoubleOutOfRange) {
  EnvGuard g("BOT_TEST_D", "1.5");
  EXPECT_THROW(bot::app::parse_double("BOT_TEST_D", 0.0, 0.0, 1.0),
               bot::app::ConfigError);
}

TEST(EnvParseStrict, AcceptsValidDouble) {
  EnvGuard g("BOT_TEST_D", "0.25");
  EXPECT_DOUBLE_EQ(bot::app::parse_double("BOT_TEST_D", 0.0, 0.0, 1.0), 0.25);
}

TEST(EnvParseStrict, BooleanAcceptsCommonForms) {
  {
    EnvGuard g("BOT_TEST_B", "true");
    EXPECT_TRUE(bot::app::parse_bool("BOT_TEST_B", false));
  }
  {
    EnvGuard g("BOT_TEST_B", "YES");
    EXPECT_TRUE(bot::app::parse_bool("BOT_TEST_B", false));
  }
  {
    EnvGuard g("BOT_TEST_B", "no");
    EXPECT_FALSE(bot::app::parse_bool("BOT_TEST_B", true));
  }
  {
    EnvGuard g("BOT_TEST_B", "off");
    EXPECT_FALSE(bot::app::parse_bool("BOT_TEST_B", true));
  }
}

TEST(EnvParseStrict, BooleanRejectsTypos) {
  EnvGuard g("BOT_TEST_B", "typo");
  EXPECT_THROW(bot::app::parse_bool("BOT_TEST_B", false),
               bot::app::ConfigError);
}

TEST(EnvParseStrict, CsvTokensStripsWhitespace) {
  EnvGuard g("BOT_TEST_CSV", " bitcoin , btc ,,  ethereum");
  const auto tokens = bot::app::parse_csv_tokens("BOT_TEST_CSV");
  ASSERT_EQ(tokens.size(), 3u);
  EXPECT_EQ(tokens[0], "bitcoin");
  EXPECT_EQ(tokens[1], "btc");
  EXPECT_EQ(tokens[2], "ethereum");
}
