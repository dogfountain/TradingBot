#pragma once

#include "types.hpp"

#include <string>

/**
 * Execution modes.
 *
 * Only `Paper` is supported at present — `Live` was a stub that silently
 * returned `false` for every order. Rather than leave that foot-gun behind,
 * `main()` now refuses to start when `PAPER_TRADING=0` until real order
 * placement (Builder-signed CLOB order submit) is implemented and reviewed.
 */
enum class ExecutionMode { Paper };

class TradeExecutor {
 public:
  explicit TradeExecutor(ExecutionMode mode);

  bool execute(const std::string& market_id, const Decision& decision,
               double implied_price);

  ExecutionMode mode() const { return mode_; }

 private:
  ExecutionMode mode_;
};
