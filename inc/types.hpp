#pragma once

#include <ctime>
#include <string>

struct MarketSnapshot {
  std::string id;
  std::string question;
  double yes_price = 0.0;
  double no_price = 0.0;
  std::time_t expires_at = 0;
  double volume = 0.0;
  double open_interest = 0.0;
  // Polymarket frontend slugs from the Gamma payload. The event slug is the
  // canonical URL segment (https://polymarket.com/event/<event_slug>). the
  // market slug is sometimes appended for sub-markets within an event.
  // Either may be empty if the API didn't return one.
  std::string slug;
  std::string event_slug;

  // Market-implied YES probability, before any fee adjustment.
  double implied_probability() const { return yes_price; }
};

// Build the canonical Polymarket URL for a market. Returns "" when no slug
// is available. the caller should suppress the link in that case rather than
// produce a broken URL.
std::string polymarket_url(const MarketSnapshot& m);

struct Decision {
  enum class Action { BUY, SKIP };

  // Why a decision ended the way it did. BUY uses `Ok`. every SKIP path
  // records a concrete reason so the TUI and log can aggregate skip causes.
  enum class Reason {
    Ok,
    BelowMinEdge,
    BelowMinEv,
    BelowMinBet,
    LowConfidence,
    NotTopEv,
    GateBlocked,
    InvalidProb,
    InvalidPrice,
    InvalidFee,
    InvalidConfig,
    Unknown,
  };

  Action action = Action::SKIP;
  Reason reason = Reason::Unknown;
  double position_size_usd = 0.0;
  // EV is per $1 staked (after fees, both sides). Post-Phase-1 convention.
  double ev = 0.0;
  // Raw Kelly fraction before applying `kelly_fraction` multiplier.
  double raw_kelly = 0.0;
  // Applied fractional Kelly used to size `position_size_usd`.
  double kelly_fraction = 0.0;
  double log_return = 0.0;
  std::time_t timestamp = 0;

  static Decision skip(Reason r = Reason::Unknown) {
    Decision d;
    d.action = Action::SKIP;
    d.reason = r;
    d.timestamp = std::time(nullptr);
    return d;
  }
  // SKIP with computed EV attached (e.g. below min_ev or min bet size).
  static Decision skip_with_ev(double ev, Reason r = Reason::Unknown) {
    Decision d;
    d.action = Action::SKIP;
    d.reason = r;
    d.ev = ev;
    d.timestamp = std::time(nullptr);
    return d;
  }
};

const char* to_string(Decision::Reason r);
