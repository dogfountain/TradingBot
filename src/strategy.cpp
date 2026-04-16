#include "strategy.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace {

// Legal probability / price window. Near-0 or near-1 inputs are rejected
// rather than clamped so garbage LLM output surfaces in the CSV as a
// concrete skip reason instead of propagating silently.
constexpr double kEps = 1e-4;

bool is_finite_pos(double v) { return std::isfinite(v) && v > 0.0; }

}  // namespace

Decision decide(double p, double price, const StrategyConfig& cfg) noexcept {
  // ---- Input validation ----------------------------------------------------
  if (!std::isfinite(p) || p <= kEps || p >= 1.0 - kEps) {
    return Decision::skip(Decision::Reason::InvalidProb);
  }
  if (!std::isfinite(price) || price <= kEps || price >= 1.0 - kEps) {
    return Decision::skip(Decision::Reason::InvalidPrice);
  }
  if (!std::isfinite(cfg.fee_rate) || cfg.fee_rate < 0.0 ||
      cfg.fee_rate >= 0.5) {
    return Decision::skip(Decision::Reason::InvalidFee);
  }
  if (!is_finite_pos(cfg.max_bet_size_usd) ||
      cfg.max_bet_size_usd < cfg.min_bet_size_usd ||
      cfg.min_bet_size_usd < 0.0 ||
      cfg.kelly_fraction <= 0.0 || cfg.kelly_fraction > 1.0 ||
      cfg.max_raw_kelly <= 0.0 || cfg.max_raw_kelly > 1.0 ||
      !is_finite_pos(cfg.kelly_base_usd)) {
    return Decision::skip(Decision::Reason::InvalidConfig);
  }

  // ---- Per-$1-staked EV with both-sides fees -------------------------------
  const double f = cfg.fee_rate;
  const double net_win  = (1.0 - f) / price - (1.0 + f);
  const double net_loss = (1.0 + f);  // magnitude. we lose stake + entry fee.
  const double ev = p * net_win - (1.0 - p) * net_loss;

  // Abs-model-edge vs quoted YES price (not EV). Guard against weak signals
  // where the model barely beats the book.
  if (cfg.min_edge > 0.0 && (p - price) < cfg.min_edge) {
    return Decision::skip_with_ev(ev, Decision::Reason::BelowMinEdge);
  }
  if (ev <= cfg.min_ev_threshold) {
    return Decision::skip_with_ev(ev, Decision::Reason::BelowMinEv);
  }

  // ---- Kelly sizing --------------------------------------------------------
  const double b = net_win / net_loss;  // odds-to-one (positive by here)
  if (!std::isfinite(b) || b <= 0.0) {
    return Decision::skip_with_ev(ev, Decision::Reason::InvalidConfig);
  }
  double raw_kelly = (p * b - (1.0 - p)) / b;
  if (!std::isfinite(raw_kelly) || raw_kelly <= 0.0) {
    return Decision::skip_with_ev(ev, Decision::Reason::BelowMinEv);
  }
  if (raw_kelly > cfg.max_raw_kelly) raw_kelly = cfg.max_raw_kelly;

  const double f_applied = std::min(1.0, raw_kelly * cfg.kelly_fraction);
  double pos = cfg.kelly_base_usd * f_applied;
  if (pos < cfg.min_bet_size_usd) {
    return Decision::skip_with_ev(ev, Decision::Reason::BelowMinBet);
  }
  if (pos > cfg.max_bet_size_usd) pos = cfg.max_bet_size_usd;

  // Expected log wealth multiplier per unit stake fraction.
  // Using the reduced binary formulation: fraction f of bankroll is risked.
  const double lr = p * std::log(1.0 + f_applied * net_win) +
                    (1.0 - p) * std::log(1.0 - f_applied * net_loss);

  Decision d;
  d.action = Decision::Action::BUY;
  d.reason = Decision::Reason::Ok;
  d.position_size_usd = pos;
  d.ev = ev;
  d.raw_kelly = raw_kelly;
  d.kelly_fraction = f_applied;
  d.log_return = std::isfinite(lr) ? lr : 0.0;
  d.timestamp = std::time(nullptr);
  return d;
}

// ---- Filter --------------------------------------------------------------
namespace {

bool contains_ci(const std::string& hay, const std::string& needle) {
  if (needle.empty()) return false;
  std::string h = hay;
  std::string n = needle;
  for (char& c : h)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  for (char& c : n)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return h.find(n) != std::string::npos;
}

}  // namespace

bool should_query_llm(const MarketSnapshot& m, const MarketFilter& f,
                      std::time_t now) noexcept {
  if (f.min_volume_usd > 0.0 && m.volume < f.min_volume_usd) return false;
  if (m.yes_price < f.min_yes_price) return false;
  if (m.yes_price > f.max_yes_price) return false;
  if (m.expires_at > 0 &&
      static_cast<double>(m.expires_at - now) < f.min_ttl_seconds)
    return false;
  constexpr double kShortHorizonSec = 86400.0;
  if (f.max_ttl_seconds > 0.0) {
    if (m.expires_at <= 0) {
      if (f.max_ttl_seconds <= kShortHorizonSec) return false;
    } else {
      const double ttl = static_cast<double>(m.expires_at - now);
      if (ttl > f.max_ttl_seconds) return false;
    }
  }
  for (const auto& ex : f.question_exclude_any) {
    if (!ex.empty() && contains_ci(m.question, ex)) return false;
  }
  if (!f.question_include_any.empty()) {
    bool hit = false;
    for (const auto& inc : f.question_include_any) {
      if (!inc.empty() && contains_ci(m.question, inc)) {
        hit = true;
        break;
      }
    }
    if (!hit) return false;
  }
  return true;
}

// ---- Reason string ------------------------------------------------------
const char* to_string(Decision::Reason r) {
  switch (r) {
    case Decision::Reason::Ok:            return "ok";
    case Decision::Reason::BelowMinEdge:  return "below_min_edge";
    case Decision::Reason::BelowMinEv:    return "below_min_ev";
    case Decision::Reason::BelowMinBet:   return "below_min_bet";
    case Decision::Reason::LowConfidence: return "low_confidence";
    case Decision::Reason::NotTopEv:      return "not_top_ev";
    case Decision::Reason::GateBlocked:   return "gate";
    case Decision::Reason::InvalidProb:   return "invalid_prob";
    case Decision::Reason::InvalidPrice:  return "invalid_price";
    case Decision::Reason::InvalidFee:    return "invalid_fee";
    case Decision::Reason::InvalidConfig: return "invalid_config";
    case Decision::Reason::Unknown:       return "unknown";
  }
  return "unknown";
}
