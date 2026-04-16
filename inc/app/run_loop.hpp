#pragma once

#include "app/config.hpp"

#include <atomic>

class PolymarketClient;
class LLMClient;
class RiskEngine;
class TradeExecutor;
class CsvLogger;
class BuyOutcomeTracker;
class CurlHttpClient;
class ProbabilityCache;
struct TuiShared;

namespace bot::app {

/** Drives the periodic market scan. returns when `run` goes false. */
void run_bot_loop(const AppConfig& cfg, PolymarketClient& pm,
                  ProbabilityCache& prob_cache, LLMClient* llm,
                  RiskEngine& risk, TradeExecutor& executor,
                  CsvLogger& logger, BuyOutcomeTracker* outcomes,
                  TuiShared* tui, std::atomic<bool>& run,
                  CurlHttpClient& binance_http);

}  // namespace bot::app
