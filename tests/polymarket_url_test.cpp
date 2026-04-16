#include "types.hpp"

#include <gtest/gtest.h>

namespace {

MarketSnapshot make(std::string id, std::string slug, std::string event_slug) {
  MarketSnapshot m;
  m.id = std::move(id);
  m.slug = std::move(slug);
  m.event_slug = std::move(event_slug);
  return m;
}

}  // namespace

TEST(PolymarketUrl, EventOnlyProducesEventLink) {
  EXPECT_EQ(polymarket_url(make("1", "", "fed-decision-in-october")),
            "https://polymarket.com/event/fed-decision-in-october");
}

TEST(PolymarketUrl, MarketOnlyProducesMarketLink) {
  EXPECT_EQ(polymarket_url(make("1", "btc-100k", "")),
            "https://polymarket.com/market/btc-100k");
}

TEST(PolymarketUrl, EventPlusSubMarketChainsBoth) {
  EXPECT_EQ(polymarket_url(make("1", "btc-up-244pm", "btc-up-or-down-april-16")),
            "https://polymarket.com/event/btc-up-or-down-april-16/btc-up-244pm");
}

TEST(PolymarketUrl, EqualSlugsCollapseToEventOnly) {
  // When the API echoes the same slug for both, don't double it in the path.
  EXPECT_EQ(polymarket_url(make("1", "fed-decision", "fed-decision")),
            "https://polymarket.com/event/fed-decision");
}

TEST(PolymarketUrl, NoSlugsReturnsEmptySoCallerSuppressesLink) {
  EXPECT_EQ(polymarket_url(make("123", "", "")), "");
}
