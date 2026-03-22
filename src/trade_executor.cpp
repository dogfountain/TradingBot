#include "trade_executor.hpp"

#include <iostream>

TradeExecutor::TradeExecutor(ExecutionMode mode) : mode_(mode) {}

bool TradeExecutor::execute(const std::string& market_id,
                             const Decision& decision,
                             double implied_price) {
  (void)implied_price;
  if (decision.action != Decision::Action::BUY) return true;
  if (mode_ == ExecutionMode::Paper) {
    std::cout << "[paper] would BUY market=" << market_id
              << " usd=" << decision.position_size_usd
              << " ev=" << decision.ev << "\n";
    return true;
  }
  return false;
}
