#include "risk_engine.hpp"

#include <cmath>
#include <ctime>
#include <stdexcept>

namespace {

// Start of the UTC day that contains `now`.
std::time_t utc_day_start(std::time_t now) {
  std::tm tm_utc{};
  gmtime_r(&now, &tm_utc);
  tm_utc.tm_hour = 0;
  tm_utc.tm_min = 0;
  tm_utc.tm_sec = 0;
  return timegm(&tm_utc);
}

}  // namespace

RiskEngine::RiskEngine(const RiskConfig& config) : config_(config) {
  if (!std::isfinite(config_.max_exposure_per_market_usd) ||
      config_.max_exposure_per_market_usd < 0.0) {
    throw std::invalid_argument(
        "RiskConfig.max_exposure_per_market_usd must be >= 0");
  }
  if (!std::isfinite(config_.max_daily_net_loss_usd) ||
      config_.max_daily_net_loss_usd < 0.0) {
    throw std::invalid_argument(
        "RiskConfig.max_daily_net_loss_usd must be >= 0");
  }
  if (config_.max_daily_trades < 0) {
    throw std::invalid_argument("RiskConfig.max_daily_trades must be >= 0");
  }
  const std::time_t now = std::time(nullptr);
  today_start_ = config_.rolling_24h ? now : utc_day_start(now);
}

void RiskEngine::maybe_reset_daily_counters_locked() {
  const std::time_t now = std::time(nullptr);
  const std::time_t boundary =
      config_.rolling_24h ? today_start_ + 86400 : utc_day_start(now);
  const bool rolled_over =
      config_.rolling_24h ? (now >= today_start_ + 86400) : (boundary > today_start_);
  if (rolled_over) {
    today_start_ = config_.rolling_24h ? now : boundary;
    trades_today_ = 0;
    daily_net_pnl_usd_ = 0.0;
  }
}

bool RiskEngine::can_execute(const std::string& market_id,
                             const Decision& decision) {
  std::lock_guard<std::mutex> lk(mu_);
  maybe_reset_daily_counters_locked();
  if (open_positions_.count(market_id)) return false;
  if (decision.position_size_usd > config_.max_exposure_per_market_usd)
    return false;
  // Block once the net drawdown meets or exceeds the cap. Positive net PnL
  // never blocks.
  if (-daily_net_pnl_usd_ >= config_.max_daily_net_loss_usd) return false;
  if (trades_today_ >= config_.max_daily_trades) return false;
  return true;
}

void RiskEngine::record_trade(const std::string& market_id,
                              const Decision& decision, double pnl) {
  (void)decision;
  std::lock_guard<std::mutex> lk(mu_);
  maybe_reset_daily_counters_locked();
  open_positions_.insert(market_id);
  ++trades_today_;
  if (std::isfinite(pnl)) daily_net_pnl_usd_ += pnl;
}

void RiskEngine::record_settlement(const std::string& market_id,
                                   double pnl_usd) {
  std::lock_guard<std::mutex> lk(mu_);
  maybe_reset_daily_counters_locked();
  open_positions_.erase(market_id);
  if (std::isfinite(pnl_usd)) daily_net_pnl_usd_ += pnl_usd;
}

void RiskEngine::close_position(const std::string& market_id) {
  std::lock_guard<std::mutex> lk(mu_);
  open_positions_.erase(market_id);
}

double RiskEngine::get_loss_today_usd() const {
  std::lock_guard<std::mutex> lk(mu_);
  return daily_net_pnl_usd_ < 0.0 ? -daily_net_pnl_usd_ : 0.0;
}

double RiskEngine::get_daily_net_pnl_usd() const {
  std::lock_guard<std::mutex> lk(mu_);
  return daily_net_pnl_usd_;
}

std::size_t RiskEngine::get_open_position_count() const {
  std::lock_guard<std::mutex> lk(mu_);
  return open_positions_.size();
}

int RiskEngine::get_trades_today() const {
  std::lock_guard<std::mutex> lk(mu_);
  return trades_today_;
}
