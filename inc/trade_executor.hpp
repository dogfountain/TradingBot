#pragma once

#include "types.hpp"

#include <string>

enum class ExecutionMode { Paper, Live };

class TradeExecutor {
 public:
  explicit TradeExecutor(ExecutionMode mode);

  bool execute(const std::string& market_id, const Decision& decision,
               double implied_price);

  ExecutionMode mode() const { return mode_; }

 private:
  ExecutionMode mode_;
};
