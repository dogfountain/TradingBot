#include "strategy.hpp"

#include <algorithm>
#include <cmath>
#include <string>

Decision decide(double p, double price, double bankroll,
                const StrategyConfig& cfg) noexcept {
  p = clamp(p, 0.0, 1.0);
  price = clamp(price, 0.001, 0.999);
  const double win_payout = (1.0 - price) * (1.0 - cfg.fee_rate);
  const double loss_payout = price;
  const double ev = p * win_payout - (1.0 - p) * loss_payout;
  if (cfg.min_edge > 0.0 && (p - price) < cfg.min_edge)
    return Decision::skip_with_ev(ev);
  if (ev <= cfg.min_ev_threshold) return Decision::skip_with_ev(ev);
  const double b = win_payout / loss_payout;
  double f_kelly = clamp((p * b - (1.0 - p)) / b, 0.0, cfg.max_raw_kelly);
  const double f = clamp(f_kelly * cfg.kelly_fraction, 0.0, 1.0);
  double pos = bankroll * f;
  if (pos < cfg.min_bet_size_usd) return Decision::skip_with_ev(ev);
  pos = std::min(pos, cfg.max_bet_size_usd);
  double lr = 0.0;
  if (f > 0.0) {
    lr = p * std::log(1.0 + (win_payout / price) * f) +
         (1.0 - p) * std::log(1.0 - f);
  }
  return {Decision::Action::BUY, pos, 0.0, ev, f, lr, std::time(nullptr)};
}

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
  // Max time-to-resolution (e.g. "within next 5 minutes" for BTC up/down).
  // If the cap is "short" (<= 24h), require a parsed end time so we can enforce it.
  // If the cap is long (e.g. 30d), allow missing endDate (Gamma is inconsistent).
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
