#include "outcome_tracker.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <regex>
#include <sstream>
#include <string_view>

#include <algorithm>

namespace {

bool env_bool(const char* key, bool dflt) {
  const char* v = std::getenv(key);
  if (!v || !v[0]) return dflt;
  if (std::strcmp(v, "1") == 0) return true;
  if (std::strcmp(v, "0") == 0) return false;
  return dflt;
}

int env_int(const char* key, int dflt) {
  const char* v = std::getenv(key);
  if (!v || !v[0]) return dflt;
  return std::atoi(v);
}

double env_double(const char* key, double dflt) {
  const char* v = std::getenv(key);
  if (!v || !v[0]) return dflt;
  char* end = nullptr;
  const double x = std::strtod(v, &end);
  if (end == v) return dflt;
  return x;
}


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

std::string read_last_csv_line(const std::string& path) {
  std::ifstream in(path);
  if (!in) return {};
  std::string line, last;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    last = std::move(line);
  }
  return last;
}

}  // namespace

std::int64_t BuyOutcomeTracker::effective_expires(const Pending& p) {
  if (p.expires_at > 0) return p.expires_at;
  return p.signal_time + 300;
}

BuyOutcomeTracker::BuyOutcomeTracker(std::string csv_path,
                                     std::string pending_path,
                                     int check_after_end_grace_sec,
                                     int abandon_after_sec)
    : csv_path_(std::move(csv_path)),
      pending_path_(std::move(pending_path)),
      stats_path_(outcome_stats_path_from_csv(csv_path_)),
      grace_after_end_sec_(check_after_end_grace_sec < 0 ? 0
                                                         : check_after_end_grace_sec),
      abandon_after_sec_(abandon_after_sec < 60 ? 864000 : abandon_after_sec) {
  gate_enabled_ = env_bool("BUY_OUTCOME_WIN_RATE_GATE", false);
  gate_min_win_rate_ =
      std::clamp(env_double("BUY_OUTCOME_MIN_WIN_RATE", 0.55), 0.0, 1.0);
  gate_min_resolved_ = std::max(0, env_int("BUY_OUTCOME_GATE_MIN_RESOLVED", 8));
  gate_lookback_ = std::max(1, env_int("BUY_OUTCOME_GATE_LOOKBACK", 30));
  {
    std::lock_guard<std::mutex> lock(mu_);
    std::ifstream test(csv_path_);
    const bool empty =
        !test || test.peek() == std::ifstream::traits_type::eof();
    if (empty) {
      std::ofstream out(csv_path_, std::ios::app);
      out << "resolved_at,signal_id,market_id,question,signal_time,entry_yes_"
             "price,bought_outcome_index,winner_outcome_index,winner_label,"
             "buy_won,running_wins,running_resolved,win_rate_pct\n";
    }
  }
  ensure_pending_file();
  ensure_stats_file();
  load_stats();
  reconcile_stats_from_csv_tail();
  load_pending();
  std::lock_guard<std::mutex> lock(mu_);
  for (const auto& p : pending_) {
    if (p.signal_id >= next_signal_id_) next_signal_id_ = p.signal_id + 1;
  }
}

bool BuyOutcomeTracker::allows_buy() const {
  std::lock_guard<std::mutex> lock(mu_);
  if (!gate_enabled_) return true;
  const int n = static_cast<int>(recent_resolved_wins_.size());
  if (n < gate_min_resolved_) return true;
  int w = 0;
  for (std::uint8_t x : recent_resolved_wins_) {
    if (x != 0) ++w;
  }
  const double wr = static_cast<double>(w) / static_cast<double>(n);
  return wr >= gate_min_win_rate_;
}

void BuyOutcomeTracker::ensure_pending_file() {
  std::ifstream in(pending_path_);
  if (in) return;
  std::ofstream out(pending_path_, std::ios::trunc);
  out << "[]";
}

void BuyOutcomeTracker::ensure_stats_file() {
  std::lock_guard<std::mutex> lock(mu_);
  std::ifstream in(stats_path_);
  if (in) return;
  wins_ = 0;
  resolved_total_ = 0;
  save_stats();
}

void BuyOutcomeTracker::reconcile_stats_from_csv_tail() {
  std::lock_guard<std::mutex> lock(mu_);
  const std::string last = read_last_csv_line(csv_path_);
  if (last.empty()) return;
  if (last.rfind("resolved_at", 0) == 0) return;
  static const std::regex k_tail(
      R"(,([01]),(\d+),(\d+),([0-9.]+)\s*$)");
  std::smatch m;
  if (resolved_total_ > 0) return;
  if (!std::regex_search(last, m, k_tail)) return;
  try {
    wins_ = std::stoi(m[2].str());
    resolved_total_ = std::stoi(m[3].str());
  } catch (...) {
    return;
  }
  save_stats();
}

void BuyOutcomeTracker::load_stats() {
  std::lock_guard<std::mutex> lock(mu_);
  std::ifstream in(stats_path_);
  if (!in) return;
  std::string raw((std::istreambuf_iterator<char>(in)),
                  std::istreambuf_iterator<char>());
  if (raw.empty()) return;
  nlohmann::json j = nlohmann::json::parse(raw, nullptr, false);
  if (!j.is_object()) return;
  wins_ = j.value("wins", 0);
  resolved_total_ = j.value("resolved", 0);
  recent_resolved_wins_.clear();
  if (j.contains("recent_win_flags") && j["recent_win_flags"].is_array()) {
    for (const auto& v : j["recent_win_flags"]) {
      if (!v.is_number()) continue;
      recent_resolved_wins_.push_back(v.get<int>() != 0 ? 1 : 0);
    }
  }
  while (static_cast<int>(recent_resolved_wins_.size()) > gate_lookback_) {
    recent_resolved_wins_.pop_front();
  }
}

void BuyOutcomeTracker::save_stats() {
  nlohmann::json j;
  j["wins"] = wins_;
  j["resolved"] = resolved_total_;
  nlohmann::json flags = nlohmann::json::array();
  for (std::uint8_t x : recent_resolved_wins_) {
    flags.push_back(static_cast<int>(x));
  }
  j["recent_win_flags"] = std::move(flags);
  std::ofstream out(stats_path_, std::ios::trunc);
  out << j.dump(2);
}

void BuyOutcomeTracker::load_pending() {
  std::lock_guard<std::mutex> lock(mu_);
  std::ifstream in(pending_path_);
  if (!in) return;
  std::string raw((std::istreambuf_iterator<char>(in)),
                  std::istreambuf_iterator<char>());
  if (raw.empty()) return;
  nlohmann::json j = nlohmann::json::parse(raw, nullptr, false);
  if (!j.is_array()) return;
  pending_.clear();
  for (const auto& item : j) {
    if (!item.is_object()) continue;
    Pending p;
    p.signal_id = item.value("signal_id", std::uint64_t{0});
    p.market_id = item.value("market_id", std::string{});
    p.question = item.value("question", std::string{});
    p.signal_time = item.value("signal_time", std::int64_t{0});
    p.expires_at = item.value("expires_at", std::int64_t{0});
    p.entry_yes_price = item.value("entry_yes_price", 0.0);
    if (!p.market_id.empty()) pending_.push_back(std::move(p));
  }
}

void BuyOutcomeTracker::save_pending() const {
  nlohmann::json arr = nlohmann::json::array();
  for (const auto& p : pending_) {
    nlohmann::json o;
    o["signal_id"] = p.signal_id;
    o["market_id"] = p.market_id;
    o["question"] = p.question;
    o["signal_time"] = p.signal_time;
    o["expires_at"] = p.expires_at;
    o["entry_yes_price"] = p.entry_yes_price;
    arr.push_back(o);
  }
  std::ofstream out(pending_path_, std::ios::trunc);
  out << arr.dump(2);
}

void BuyOutcomeTracker::record_buy(const MarketSnapshot& market,
                                   const Decision& decision, double yes_price) {
  if (decision.action != Decision::Action::BUY) return;
  std::lock_guard<std::mutex> lock(mu_);
  for (const auto& ex : pending_) {
    if (ex.market_id == market.id) return;
  }
  Pending p;
  p.signal_id = next_signal_id_++;
  p.market_id = market.id;
  p.question = market.question;
  p.signal_time = static_cast<std::int64_t>(decision.timestamp);
  p.expires_at = static_cast<std::int64_t>(market.expires_at);
  p.entry_yes_price = yes_price;
  pending_.push_back(std::move(p));
  save_pending();
}

void BuyOutcomeTracker::poll(const PolymarketClient& pm) {
  const std::time_t now = std::time(nullptr);
  std::vector<Pending> to_check;
  {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<Pending> still;
    for (auto& p : pending_) {
      const std::int64_t exp = effective_expires(p);
      if (now < exp + grace_after_end_sec_) {
        still.push_back(std::move(p));
        continue;
      }
      if (now > p.signal_time + abandon_after_sec_) {
        continue;
      }
      to_check.push_back(std::move(p));
    }
    pending_ = std::move(still);
    save_pending();
  }

  for (auto& p : to_check) {
    const auto r = pm.get_market_resolution(p.market_id);
    if (!r.has_value() || !r->winning_outcome_index.has_value()) {
      std::lock_guard<std::mutex> lock(mu_);
      pending_.push_back(std::move(p));
      save_pending();
      continue;
    }
    const bool buy_won = (r->winning_outcome_index.value() == 0);
    double rate = 0.0;
    {
      std::lock_guard<std::mutex> lock(mu_);
      wins_ += buy_won ? 1 : 0;
      resolved_total_ += 1;
      recent_resolved_wins_.push_back(buy_won ? 1 : 0);
      while (static_cast<int>(recent_resolved_wins_.size()) > gate_lookback_) {
        recent_resolved_wins_.pop_front();
      }
      save_stats();
      rate = resolved_total_ > 0
                 ? (100.0 * static_cast<double>(wins_) /
                    static_cast<double>(resolved_total_))
                 : 0.0;
      std::ofstream out(csv_path_, std::ios::app);
      const std::time_t resolved_at = std::time(nullptr);
      out << std::fixed << static_cast<std::int64_t>(resolved_at) << ','
          << p.signal_id << ',' << csv_escape(p.market_id) << ','
          << csv_escape(p.question) << ',' << p.signal_time << ','
          << p.entry_yes_price << ",0," << *r->winning_outcome_index << ','
          << csv_escape(r->winning_label) << ',' << (buy_won ? 1 : 0) << ','
          << wins_ << ',' << resolved_total_ << ',' << std::setprecision(2)
          << rate << '\n';
      out.flush();
    }
  }
}
