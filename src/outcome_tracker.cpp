#include "outcome_tracker.hpp"

#include "llm_memory.hpp"
#include "risk_engine.hpp"
#include "util/atomic_json.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string_view>

namespace {

// Outcome stats schema version. Bump on breaking field renames; handlers
// below tolerate reading a forward-compatible superset.
constexpr int kOutcomeStatsSchema = 1;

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

std::vector<std::string> split_csv_line(std::string_view line) {
  std::vector<std::string> fields;
  std::string cur;
  cur.reserve(64);
  bool in_quotes = false;
  for (std::size_t i = 0; i < line.size(); ++i) {
    const char c = line[i];
    if (in_quotes) {
      if (c == '"') {
        if (i + 1 < line.size() && line[i + 1] == '"') {
          cur += '"';
          ++i;
        } else {
          in_quotes = false;
        }
      } else {
        cur += c;
      }
    } else {
      if (c == '"') {
        in_quotes = true;
      } else if (c == ',') {
        fields.push_back(std::move(cur));
        cur.clear();
      } else {
        cur += c;
      }
    }
  }
  fields.push_back(std::move(cur));
  return fields;
}

double yes_position_pnl_usd(double stake_usd, double yes_price, bool won) {
  if (stake_usd <= 0.0) return 0.0;
  const double p = std::clamp(yes_price, 0.001, 0.999);
  if (!won) return -stake_usd;
  return stake_usd * (1.0 - p) / p;
}

}  // namespace

std::int64_t BuyOutcomeTracker::effective_expires(const Pending& p) {
  if (p.expires_at > 0) return p.expires_at;
  return p.signal_time + 300;
}

void BuyOutcomeTracker::ensure_csv_header() {
  std::ifstream test(csv_path_);
  const bool empty =
      !test || test.peek() == std::ifstream::traits_type::eof();
  if (!empty) return;
  std::ofstream out(csv_path_, std::ios::app);
  out << "resolved_at,signal_id,market_id,question,signal_time,entry_yes_"
         "price,bought_outcome_index,winner_outcome_index,winner_label,"
         "buy_won,running_wins,running_resolved,win_rate_pct\n";
}

void BuyOutcomeTracker::ensure_pending_file() {
  std::ifstream in(pending_path_);
  if (in) return;
  // Atomic write so the first ever create is also crash-safe.
  bot::util::write_json_atomic(pending_path_, nlohmann::json::array());
}

void BuyOutcomeTracker::ensure_stats_file() {
  std::lock_guard<std::mutex> lock(mu_);
  std::ifstream in(stats_path_);
  if (in) return;
  wins_ = 0;
  resolved_total_ = 0;
  recent_resolved_wins_.clear();
  persist_stats_locked();
}

void BuyOutcomeTracker::rebuild_ledger_from_csv_locked() {
  std::ifstream in(csv_path_);
  if (!in) return;
  std::string line;
  bool header_seen = false;
  std::vector<std::uint8_t> seq;
  seq.reserve(512);
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    if (!header_seen) {
      header_seen = true;
      if (line.rfind("resolved_at", 0) == 0) continue;
    }
    const auto fields = split_csv_line(line);
    if (fields.size() < 12) continue;
    int bw = 0;
    try {
      bw = std::stoi(fields[9]);
    } catch (...) {
      continue;
    }
    seq.push_back(static_cast<std::uint8_t>(bw != 0 ? 1 : 0));
  }
  if (seq.empty()) return;

  resolved_total_ = static_cast<int>(seq.size());
  wins_ = 0;
  for (std::uint8_t x : seq) {
    if (x != 0) ++wins_;
  }
  recent_resolved_wins_.clear();
  const int n = resolved_total_;
  const int take = std::min(gate_lookback_, n);
  for (int i = n - take; i < n; ++i) {
    recent_resolved_wins_.push_back(seq[static_cast<std::size_t>(i)]);
  }
}

void BuyOutcomeTracker::load_ledger_from_stats_json_locked() {
  nlohmann::json j;
  auto r = bot::util::load_json_safe(stats_path_, j);
  if (!r.ok) {
    if (r.corrupt) {
      std::cerr << "[outcome_tracker] stats JSON corrupt; starting with in-"
                   "memory counters and will re-persist on next update. "
                   "Corrupt copy: "
                << r.corrupt_copy_path << '\n';
    }
    return;
  }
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

void BuyOutcomeTracker::load_ledger_on_startup() {
  std::lock_guard<std::mutex> lock(mu_);
  rebuild_ledger_from_csv_locked();
  if (resolved_total_ == 0) load_ledger_from_stats_json_locked();
  persist_stats_locked();
}

void BuyOutcomeTracker::persist_stats_locked() {
  nlohmann::json j;
  j["schema"] = kOutcomeStatsSchema;
  j["wins"] = wins_;
  j["resolved"] = resolved_total_;
  nlohmann::json flags = nlohmann::json::array();
  for (std::uint8_t x : recent_resolved_wins_) {
    flags.push_back(static_cast<int>(x));
  }
  j["recent_win_flags"] = std::move(flags);
  bot::util::write_json_atomic(stats_path_, j);
}

void BuyOutcomeTracker::load_pending_locked() {
  nlohmann::json j;
  auto r = bot::util::load_json_safe(pending_path_, j);
  if (!r.ok) {
    if (r.corrupt) {
      std::cerr << "[outcome_tracker] pending JSON corrupt; starting with "
                   "an empty in-memory pending set. Corrupt copy: "
                << r.corrupt_copy_path << '\n';
    }
    return;
  }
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
    p.entry_stake_usd = item.value("entry_stake_usd", 0.0);
    p.llm_thought = item.value("llm_thought", std::string{});
    if (!p.market_id.empty()) pending_.push_back(std::move(p));
  }
}

void BuyOutcomeTracker::save_pending_locked() const {
  nlohmann::json arr = nlohmann::json::array();
  for (const auto& p : pending_) {
    nlohmann::json o;
    o["signal_id"] = p.signal_id;
    o["market_id"] = p.market_id;
    o["question"] = p.question;
    o["signal_time"] = p.signal_time;
    o["expires_at"] = p.expires_at;
    o["entry_yes_price"] = p.entry_yes_price;
    o["entry_stake_usd"] = p.entry_stake_usd;
    if (!p.llm_thought.empty()) o["llm_thought"] = p.llm_thought;
    arr.push_back(o);
  }
  bot::util::write_json_atomic(pending_path_, arr);
}

BuyOutcomeTracker::BuyOutcomeTracker(std::string csv_path,
                                     std::string pending_path,
                                     int check_after_end_grace_sec,
                                     int abandon_after_sec, RiskEngine* risk)
    : csv_path_(std::move(csv_path)),
      pending_path_(std::move(pending_path)),
      stats_path_(outcome_stats_path_from_csv(csv_path_)),
      grace_after_end_sec_(check_after_end_grace_sec < 0
                               ? 0
                               : check_after_end_grace_sec),
      abandon_after_sec_(abandon_after_sec < 60 ? 864000 : abandon_after_sec),
      risk_engine_(risk) {
  // Advisory single-writer lock. If another process already holds it we log
  // and continue anyway (file IO still guarded by our in-process mutex);
  // atomic rename keeps individual writes safe, only the cross-process
  // ordering of wins/resolved counters would be undefined.
  writer_lock_ = std::make_unique<bot::util::ProcessLock>(stats_path_ + ".lock");

  gate_enabled_ = env_bool("BUY_OUTCOME_WIN_RATE_GATE", false);
  gate_min_win_rate_ =
      std::clamp(env_double("BUY_OUTCOME_MIN_WIN_RATE", 0.55), 0.0, 1.0);
  gate_min_resolved_ = std::max(0, env_int("BUY_OUTCOME_GATE_MIN_RESOLVED", 8));
  gate_lookback_ = std::max(1, env_int("BUY_OUTCOME_GATE_LOOKBACK", 30));

  ensure_csv_header();
  ensure_pending_file();
  ensure_stats_file();
  load_ledger_on_startup();
  {
    std::lock_guard<std::mutex> lock(mu_);
    load_pending_locked();
    for (const auto& p : pending_) {
      if (p.signal_id >= next_signal_id_) next_signal_id_ = p.signal_id + 1;
    }
  }
}

OutcomeHudSnapshot BuyOutcomeTracker::hud_snapshot() const {
  std::lock_guard<std::mutex> lock(mu_);
  OutcomeHudSnapshot h;
  h.wins = wins_;
  h.resolved = resolved_total_;
  h.pending = static_cast<int>(pending_.size());
  for (std::uint8_t x : recent_resolved_wins_) {
    ++h.recent_n;
    if (x != 0) ++h.recent_wins;
  }
  return h;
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

void BuyOutcomeTracker::record_buy(const MarketSnapshot& market,
                                   const Decision& decision, double yes_price,
                                   std::string llm_thought) {
  if (decision.action != Decision::Action::BUY) return;
  if (llm_thought == "(cached p)" || llm_thought == "—" ||
      llm_thought == "— (no LLM)")
    llm_thought.clear();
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
  p.entry_stake_usd = std::max(0.0, decision.position_size_usd);
  p.llm_thought = std::move(llm_thought);
  pending_.push_back(std::move(p));
  save_pending_locked();
}

void BuyOutcomeTracker::poll(const PolymarketClient& pm) {
  const std::time_t now = std::time(nullptr);
  std::vector<Pending> checking;
  {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<Pending> still;
    still.reserve(pending_.size());
    for (auto& p : pending_) {
      const std::int64_t exp = effective_expires(p);
      if (now < exp + grace_after_end_sec_) {
        still.push_back(std::move(p));
        continue;
      }
      if (now > p.signal_time + abandon_after_sec_) continue;
      checking.push_back(std::move(p));
    }
    pending_ = std::move(still);
    save_pending_locked();
  }

  for (auto& p : checking) {
    const auto r = pm.get_market_resolution(p.market_id);
    if (!r.has_value() || !r->winning_outcome_index.has_value()) {
      std::lock_guard<std::mutex> lock(mu_);
      pending_.push_back(std::move(p));
      save_pending_locked();
      continue;
    }

    const bool buy_won = (r->winning_outcome_index.value() == 0);
    const double pnl_usd =
        yes_position_pnl_usd(p.entry_stake_usd, p.entry_yes_price, buy_won);

    {
      std::lock_guard<std::mutex> lock(mu_);
      wins_ += buy_won ? 1 : 0;
      resolved_total_ += 1;
      recent_resolved_wins_.push_back(buy_won ? 1 : 0);
      while (static_cast<int>(recent_resolved_wins_.size()) > gate_lookback_) {
        recent_resolved_wins_.pop_front();
      }
      persist_stats_locked();
      const double rate =
          resolved_total_ > 0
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

    if (risk_engine_) risk_engine_->record_settlement(p.market_id, pnl_usd);
    if (env_bool("LLM_BUY_MEMORY_ENABLE", true) && !p.llm_thought.empty()) {
      std::string mem_path = llm_memory_path_from_csv(csv_path_);
      const char* mp = std::getenv("LLM_BUY_MEMORY_PATH");
      if (mp && mp[0]) mem_path = mp;
      append_buy_memory_entry(mem_path, p.question, p.llm_thought, buy_won);
    }
  }
}
