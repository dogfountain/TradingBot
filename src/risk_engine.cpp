#include "risk_engine.hpp"

#include <ctime>

RiskEngine::RiskEngine(const RiskConfig& config)
    : config_(config), today_start_(std::time(nullptr)) {}

void RiskEngine::maybe_reset_daily_counters() {
  const std::time_t now = std::time(nullptr);
  if (now >= today_start_ + 86400) {
    today_start_ = now;
    trades_today_ = 0;
    loss_today_usd_ = 0.0;
  }
}

bool RiskEngine::can_execute(const std::string& market_id,
                             const Decision& decision) {
  maybe_reset_daily_counters();
  if (open_positions_.count(market_id)) return false;
  if (decision.position_size_usd > config_.max_exposure_per_market_usd)
    return false;
  if (loss_today_usd_ >= config_.max_daily_loss_usd) return false;
  if (trades_today_ >= config_.max_daily_trades) return false;
  return true;
}

void RiskEngine::record_trade(const std::string& market_id,
                              const Decision& decision, double pnl) {
  (void)decision;
  open_positions_.insert(market_id);
  ++trades_today_;
  if (pnl < 0.0) loss_today_usd_ += -pnl;
}

void RiskEngine::record_settlement(const std::string& market_id,
                                   double pnl_usd) {
  open_positions_.erase(market_id);
  if (pnl_usd < 0.0) loss_today_usd_ += -pnl_usd;
}

void RiskEngine::close_position(const std::string& market_id) {
  open_positions_.erase(market_id);
}
