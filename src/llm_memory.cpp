#include "llm_memory.hpp"

#include "util/atomic_json.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string_view>

namespace {

std::mutex g_llm_memory_mutex;

int env_int(const char* key, int dflt) {
  const char* v = std::getenv(key);
  if (!v || !v[0]) return dflt;
  return std::atoi(v);
}

void trim_in_place(std::string& s, std::size_t max_len) {
  if (s.size() > max_len) s.resize(max_len);
}

}  // namespace

std::string llm_memory_path_from_csv(const std::string& buy_outcome_csv_path) {
  constexpr std::string_view suf = ".csv";
  if (buy_outcome_csv_path.size() >= suf.size() &&
      buy_outcome_csv_path.compare(buy_outcome_csv_path.size() - suf.size(),
                                   suf.size(), suf) == 0) {
    return std::string(buy_outcome_csv_path.data(),
                       buy_outcome_csv_path.size() - suf.size()) +
           ".llm_memory.json";
  }
  return buy_outcome_csv_path + ".llm_memory.json";
}

void append_buy_memory_entry(const std::string& path, std::string question,
                             std::string thought, bool yes_outcome_won) {
  if (path.empty()) return;
  trim_in_place(question, 400);
  const int max_th = env_int("LLM_BUY_MEMORY_MAX_THOUGHT_CHARS", 4000);
  trim_in_place(thought, static_cast<std::size_t>(std::max(1, max_th)));

  std::lock_guard<std::mutex> lock(g_llm_memory_mutex);

  // Load existing memory. If the file is CORRUPT, do NOT overwrite — the
  // side-car copy is already stashed by load_json_safe; skip this append so
  // the operator can recover. The previous implementation silently reset to
  // [] which could wipe weeks of context.
  nlohmann::json arr = nlohmann::json::array();
  nlohmann::json loaded;
  auto r = bot::util::load_json_safe(path, loaded);
  if (r.corrupt) {
    std::cerr << "[llm_memory] refusing to append: " << path
              << " is corrupt (side-car " << r.corrupt_copy_path
              << "). Resolve the file manually before new memory is kept.\n";
    return;
  }
  if (r.ok && loaded.is_array()) arr = std::move(loaded);

  nlohmann::json o;
  o["question"] = std::move(question);
  o["thought"] = std::move(thought);
  o["yes_won"] = yes_outcome_won;
  o["outcome"] = yes_outcome_won ? "correct" : "incorrect";
  arr.push_back(std::move(o));
  const int cap = env_int("LLM_BUY_MEMORY_MAX_ENTRIES", 12);
  while (static_cast<int>(arr.size()) > std::max(1, cap))
    arr.erase(arr.begin());

  bot::util::write_json_atomic(path, arr);
}

std::string load_buy_memory_for_prompt(const std::string& path) {
  if (path.empty()) return {};
  const int max_entries = env_int("LLM_BUY_MEMORY_MAX_ENTRIES", 12);
  const int max_chars = env_int("LLM_BUY_MEMORY_MAX_CHARS_TOTAL", 8000);

  std::lock_guard<std::mutex> lock(g_llm_memory_mutex);
  nlohmann::json j;
  auto r = bot::util::load_json_safe(path, j);
  if (!r.ok || !j.is_array() || j.empty()) return {};

  const int n = static_cast<int>(j.size());
  const int start = std::max(0, n - max_entries);

  std::string out;
  out.reserve(static_cast<std::size_t>(std::min(max_chars, 16384)));
  out +=
      "--- Past BUY signals (your reasoning vs outcome) ---\n"
      "For each past trade we bought YES; after resolution, YES either won or "
      "lost.\n"
      "Learn from mistakes and reinforce good analysis. Each new market is "
      "independent — do not copy old P(YES) numbers; use this only for "
      "calibration and reasoning quality.\n\n";

  for (int i = n - 1; i >= start; --i) {
    const std::size_t idx = static_cast<std::size_t>(i);
    if (!j[idx].is_object()) continue;
    const bool won = j[idx].value("yes_won", false);
    const std::string q = j[idx].value("question", std::string{});
    const std::string t = j[idx].value("thought", std::string{});
    out += "[";
    out += (won ? "CORRECT — YES won" : "INCORRECT — YES lost");
    out += "]\nQuestion: ";
    out += q;
    out += "\nYour reasoning:\n";
    out += t;
    out += "\n---\n";
    if (static_cast<int>(out.size()) >= max_chars) break;
  }

  if (out.size() > static_cast<std::size_t>(max_chars))
    out.resize(static_cast<std::size_t>(max_chars));
  return out;
}
