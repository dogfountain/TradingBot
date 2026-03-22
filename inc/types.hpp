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

  double implied_probability() const { return yes_price; }
};

struct Decision {
  enum class Action { BUY, SKIP, HOLD };
  Action action = Action::SKIP;
  double position_size_usd = 0.0;
  double position_size_shares = 0.0;
  double ev = 0.0;
  double kelly_fraction = 0.0;
  double log_return = 0.0;
  std::time_t timestamp = 0;

  static Decision skip() {
    return {Action::SKIP, 0.0, 0.0, 0.0, 0.0, 0.0, std::time(nullptr)};
  }
  /** SKIP with computed EV (e.g. below min_ev or min bet size) for logging/TUI. */
  static Decision skip_with_ev(double ev) {
    return {Action::SKIP, 0.0, 0.0, ev, 0.0, 0.0, std::time(nullptr)};
  }
};
