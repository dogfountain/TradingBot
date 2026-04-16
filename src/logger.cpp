#include "logger.hpp"

#include <cstring>
#include <iomanip>
#include <sstream>

namespace {

std::string csv_escape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 2);
  bool need_quote = false;
  for (char c : s) {
    if (c == '"' || c == ',' || c == '\n' || c == '\r') need_quote = true;
  }
  if (need_quote) out += '"';
  for (char c : s) {
    if (c == '"') out += "\"\"";
    else out += c;
  }
  if (need_quote) out += '"';
  return out;
}

}  // namespace

CsvLogger::CsvLogger(std::string path) : out_(path, std::ios::app) {
  std::lock_guard<std::mutex> lock(mu_);
  if (out_.tellp() == 0) {
    out_ << "timestamp,market_id,question,price,p,cache_hit,filter_passed,"
            "action,reason,position_size,ev_per_dollar,raw_kelly,kelly_fraction,"
            "log_return,loss_today,config_kelly_base,config_kelly,"
            "config_min_ev,config_min_edge,config_fee_rate,ttl_sec\n";
  }
}

void CsvLogger::log(const MarketSnapshot& market, double price, double p,
                    bool cache_hit, bool filter_passed, const Decision& decision,
                    double loss_today, const StrategyConfig& strat, double ttl_sec,
                    const char* skip_reason) {
  std::lock_guard<std::mutex> lock(mu_);
  std::ostringstream ts;
  ts << std::fixed << decision.timestamp;
  const char* act = "SKIP";
  if (decision.action == Decision::Action::BUY) act = "BUY";
  else if (skip_reason && std::strcmp(skip_reason, "gate") == 0)
    act = "SKIP_GATE";
  // Prefer the explicit `skip_reason` arg (override from main.cpp) over the
  // embedded decision reason, but fall back to the structured enum.
  const char* reason =
      skip_reason ? skip_reason : to_string(decision.reason);
  out_ << ts.str() << ',' << csv_escape(market.id) << ','
       << csv_escape(market.question) << ',' << price << ',' << p << ','
       << (cache_hit ? "1" : "0") << ',' << (filter_passed ? "1" : "0") << ','
       << act << ',' << reason << ',' << decision.position_size_usd << ','
       << decision.ev << ',' << decision.raw_kelly << ','
       << decision.kelly_fraction << ',' << decision.log_return << ','
       << loss_today << ',' << strat.kelly_base_usd << ',' << strat.kelly_fraction
       << ',' << strat.min_ev_threshold << ',' << strat.min_edge << ','
       << strat.fee_rate << ',' << ttl_sec << '\n';
  out_.flush();
}
