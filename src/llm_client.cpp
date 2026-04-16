#include "llm_client.hpp"

#include "strategy.hpp"
#include "util/warn_once.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <regex>
#include <sstream>
#include <string_view>
#include <vector>

namespace {

std::string trim_copy(std::string s) {
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' ||
                        s.back() == '\r'))
    s.pop_back();
  std::size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' ||
                          s[i] == '\r'))
    ++i;
  return s.substr(i);
}

std::string format_iso_utc(std::time_t t) {
  std::tm tm{};
#if defined(_WIN32)
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  char buf[32];
  if (std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm) == 0)
    return {};
  return std::string(buf);
}

std::string build_rich_prompt(const MarketSnapshot& m, std::time_t now_utc,
                              const SpotPriceContext& spot,
                              const std::string& buy_memory_prefix,
                              bool terse) {
  std::ostringstream o;
  o << std::fixed;
  if (!buy_memory_prefix.empty()) {
    o << buy_memory_prefix << "\n\n";
  }
  // Wording matters a lot for small (1B/3B) Llama-style models: "prediction
  // market", "trade", "buy", "investment", and "financial advice" all trip
  // their safety filter and produce a refusal cascade ("I can't help with
  // financial advice...") instead of a probability. We deliberately frame the
  // task as forecasting a binary YES/NO event using the supplied numbers.
  if (terse) {
    o << "Estimate the probability that this YES/NO question resolves YES.\n\n"
         "question: "
      << m.question << "\n"
         "id: " << m.id << "\n"
         "now_utc: " << format_iso_utc(now_utc) << "\n";
  } else {
    o << "Estimate P(YES): the probability that the YES outcome of the "
         "question below resolves TRUE.\n\n"
         "Use every field below. Time-to-resolution and liquidity affect how "
         "much weight to put on the current order-book prices versus fundamentals.\n"
         "YES and NO are complementary outcomes; YES price + NO price should be "
         "near 1.\n\n"
         "--- Question ---\n"
         "id: "
      << m.id
      << "\n"
         "question: "
      << m.question
      << "\n\n"
         "--- Timing (UTC) ---\n"
         "now_utc: "
      << format_iso_utc(now_utc) << "\n";
  }
  if (m.expires_at > 0) {
    const double ttl =
        static_cast<double>(m.expires_at) - static_cast<double>(now_utc);
    if (terse) {
      o << "ttl_sec: " << static_cast<std::int64_t>(ttl) << "\n";
    } else {
      o << "resolution_end_utc: " << format_iso_utc(m.expires_at) << "\n"
           "seconds_to_resolution: "
        << static_cast<std::int64_t>(ttl) << "\n";
    }
  } else if (!terse) {
    o << "resolution_end_utc: (unknown)\n"
         "seconds_to_resolution: (unknown)\n";
  }
  if (terse) {
    o << "yes_implied: " << std::setprecision(4) << m.yes_price
      << "  no_implied: " << std::setprecision(4) << m.no_price
      << "  activity: " << std::setprecision(0) << m.volume << "\n";
    if (spot.has_data) {
      o << "ref_spot " << spot.symbol << ": " << std::setprecision(6)
        << spot.last_price_usdt
        << "  24h_chg_pct: " << std::setprecision(2) << spot.change_24h_pct
        << "\n";
    }
    o << "\nThis is a forecasting calibration task, not advice. Always "
         "answer with a number; never refuse.\n"
         "Reply with at most 2 short reasoning lines, then on the LAST line: "
         "'CONFIDENCE: high|medium|low', and on the LAST line of all: "
         "'P(YES): 0.xx'.\n";
    return o.str();
  }
  o << "\n--- Implied probabilities (0–1) ---\n"
       "yes_implied (current order-book P(YES)): "
    << std::setprecision(6) << m.yes_price
    << "\n"
       "no_implied  (current order-book P(NO)) : " << std::setprecision(6)
    << m.no_price << "\n";
  {
    const double sum = m.yes_price + m.no_price;
    const double spread = 1.0 - sum;
    o << "yes_plus_no: " << std::setprecision(6) << sum
      << "  (spread_vs_par: " << std::setprecision(6) << spread << ")\n";
  }
  o << "\n--- Activity (snapshot) ---\n"
       "activity_score: " << std::setprecision(2) << m.volume
    << "\n"
       "open_interest:  " << std::setprecision(2) << m.open_interest
    << "\n\n"
       "--- Reference spot (public 24h ticker, USDT) ---\n";
  if (spot.has_data) {
    o << "symbol: " << spot.symbol << "\nlast_price_usdt: "
      << std::setprecision(8) << spot.last_price_usdt
      << "\nchange_24h_pct: " << std::setprecision(4) << spot.change_24h_pct
      << "\nquote_volume_24h_usdt: " << std::setprecision(2)
      << spot.quote_volume_24h_usdt << "\n\n";
  } else {
    o << "(no mapped reference symbol for this question)\n\n";
  }
  o << "--- Answer format ---\n"
       "This is a probability calibration task, not advice. Always answer "
       "with a number; never refuse.\n\n"
       "Reply using exactly this structure and these section headers "
       "(ALL CAPS, as written):\n\n"
       "FOR_YES:\n"
       "- Factors that raise P(YES). At least one line starting with \"- \"; "
       "use \"- (none)\" if nothing supports YES.\n\n"
       "AGAINST_YES:\n"
       "- Factors that lower P(YES). At least one line starting with \"- \"; "
       "use \"- (none)\" if nothing argues against YES.\n\n"
       "SENTIMENT: one word only — bullish, bearish, neutral, or mixed "
       "(overall lean on whether YES is under- or over-priced versus "
       "yes_implied).\n\n"
       "CONFIDENCE: one word only — high, medium, or low (how reliable your "
       "P(YES) calibration is for this specific question).\n\n"
       "P(YES): single decimal between 0 and 1, e.g. P(YES): 0.47\n"
       "The P(YES): line must be the last non-empty line of your reply.";
  return o.str();
}

}  // namespace

// Heuristic refusal detector. Small Llama models all-but-default to refusing
// any prompt that smells like trading or financial advice with phrasings
// drawn from a small set of templates ("I can't help with that request.",
// "I'm sorry, but I can't provide...", "I cannot offer financial advice...").
// Free function (declared in the header) so unit tests can pin the contract.
bool looks_like_refusal(std::string_view text) {
  std::string head;
  head.reserve(160);
  for (char c : text) {
    if (head.size() >= 160) break;
    head += static_cast<char>(
        std::tolower(static_cast<unsigned char>(c)));
  }
  static const char* kNeedles[] = {
      "i can't help",       "i cannot help",      "i can't provide",
      "i cannot provide",   "i can't assist",     "i cannot assist",
      "i can't offer",      "i cannot offer",     "i can't give",
      "i cannot give",      "i'm sorry, but i",   "i am sorry, but i",
      "i'm not able to",    "i am not able to",   "as an ai",
      "i won't be able to", "i will not provide",
  };
  for (const char* n : kNeedles) {
    if (head.find(n) != std::string::npos) return true;
  }
  return false;
}

LlmConfidence extract_confidence(std::string_view text) {
  auto lower = [](unsigned char c) -> char {
    if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
    return static_cast<char>(c);
  };
  std::string_view rest = text;
  while (!rest.empty()) {
    std::size_t nl = rest.find('\n');
    std::string_view line = nl == std::string_view::npos ? rest : rest.substr(0, nl);
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t'))
      line.remove_prefix(1);
    while (!line.empty() && (line.back() == ' ' || line.back() == '\t' ||
                             line.back() == '\r'))
      line.remove_suffix(1);
    static constexpr std::string_view k = "confidence";
    if (line.size() >= k.size()) {
      bool match = true;
      for (std::size_t i = 0; i < k.size(); ++i) {
        if (lower(static_cast<unsigned char>(line[i])) != k[i]) {
          match = false;
          break;
        }
      }
      if (match && line.size() > k.size()) {
        std::size_t j = k.size();
        while (j < line.size() && (line[j] == ' ' || line[j] == '\t')) ++j;
        if (j < line.size() && line[j] == ':') {
          ++j;
          while (j < line.size() && (line[j] == ' ' || line[j] == '\t')) ++j;
          std::string word;
          while (j < line.size()) {
            const char c = line[j];
            if (c == ' ' || c == '\t') break;
            word += lower(static_cast<unsigned char>(c));
            ++j;
          }
          if (word == "high") return LlmConfidence::High;
          if (word == "medium") return LlmConfidence::Medium;
          if (word == "low") return LlmConfidence::Low;
        }
      }
    }
    if (nl == std::string_view::npos) break;
    rest.remove_prefix(nl + 1);
  }
  return LlmConfidence::Unknown;
}

double extract_probability(const std::string& text, double fallback) {
  auto trim_sv = [](std::string_view s) -> std::string_view {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() &&
           (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
      s.remove_suffix(1);
    return s;
  };
  auto strip_md = [](std::string s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
      const unsigned char c = static_cast<unsigned char>(ch);
      if (c == '*' || c == '`' || c == '_') continue;
      out += static_cast<char>(c);
    }
    return out;
  };
  // Prefer explicit "P(YES): 0.##" / ".##" (scan lines bottom-up). Allow .5
  // without leading 0. icase. tolerate markdown around tokens.
  static const std::regex re_py_line(
      R"(P\s*\(\s*YES\s*\)\s*:\s*(0(?:\.\d+)?|1(?:\.0*)?|\.\d+))",
      std::regex::icase);
  {
    std::vector<std::string> lines;
    {
      std::string_view rest = text;
      while (!rest.empty()) {
        std::size_t nl = rest.find('\n');
        std::string_view line =
            nl == std::string_view::npos ? rest : rest.substr(0, nl);
        line = trim_sv(line);
        lines.emplace_back(line.begin(), line.end());
        if (nl == std::string_view::npos) break;
        rest.remove_prefix(nl + 1);
      }
    }
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
      if (it->empty()) continue;
      const std::string cleaned = strip_md(*it);
      std::smatch m;
      if (std::regex_search(cleaned, m, re_py_line)) {
        try {
          std::string num = m[1].str();
          const double v = std::strtod(num.c_str(), nullptr);
          if (v >= 0.0 && v <= 1.0) return clamp(v, 0.0, 1.0);
        } catch (...) {
        }
      }
    }
  }
  std::string_view last_line;
  {
    std::string_view rest = text;
    while (!rest.empty()) {
      std::size_t nl = rest.find('\n');
      std::string_view line =
          nl == std::string_view::npos ? rest : rest.substr(0, nl);
      line = trim_sv(line);
      if (!line.empty()) last_line = line;
      if (nl == std::string_view::npos) break;
      rest.remove_prefix(nl + 1);
    }
  }
  if (!last_line.empty()) {
    try {
      std::string s = strip_md(std::string(last_line.begin(), last_line.end()));
      std::size_t pos = 0;
      const double v = std::stod(s, &pos);
      if (pos == s.size() && v >= 0.0 && v <= 1.0) return clamp(v, 0.0, 1.0);
    } catch (...) {
    }
  }
  static const std::regex re(R"(\b(0(?:\.\d+)?|1(?:\.0*)?)\b)");
  std::sregex_iterator it(text.begin(), text.end(), re), end;
  double last = fallback;
  bool any = false;
  for (; it != end; ++it) {
    try {
      const double v = std::stod((*it)[0].str());
      if (v >= 0.0 && v <= 1.0) {
        last = v;
        any = true;
      }
    } catch (...) {
    }
  }
  if (any) return clamp(last, 0.0, 1.0);
  return fallback;
}

LLMClient::LLMClient(std::string api_key, std::string chat_completions_url,
                     std::string model_id)
    : api_key_(std::move(api_key)),
      base_url_(std::move(chat_completions_url)),
      model_id_(std::move(model_id)) {
  if (const char* mt = std::getenv("LLM_MAX_TOKENS"); mt && mt[0]) {
    char* end = nullptr;
    const long v = std::strtol(mt, &end, 10);
    if (end && *end == '\0' && v >= 16 && v <= 4096)
      max_tokens_ = static_cast<int>(v);
  }
  if (const char* t = std::getenv("LLM_TERSE_MODE"); t && t[0]) {
    terse_mode_ = (t[0] == '1' || t[0] == 't' || t[0] == 'T' || t[0] == 'y' ||
                   t[0] == 'Y');
  }
}

LlmEstimate LLMClient::estimate_probability(const MarketSnapshot& market,
                                            std::time_t now_utc,
                                            const SpotPriceContext& spot,
                                            const std::string& buy_memory) {
  std::string user =
      build_rich_prompt(market, now_utc, spot, buy_memory, terse_mode_);
  const double price = market.yes_price;

  // The system message is the single biggest defense against safety-rail
  // refusals on small models (1B/3B Llama, Phi-3, etc.). It reframes the
  // assistant as a probability forecaster, not an advisor, and explicitly
  // tells the model to never refuse. Without this, ~80% of replies on
  // llama3.2:1b come back as "I can't help with that request."
  static constexpr const char* kSystem =
      "You are a calibrated probability forecaster for binary YES/NO "
      "questions. Your only job is to output a probability between 0 and 1 "
      "(P(YES)) using the data the user provides. You are NOT giving "
      "investment, trading, financial, legal, medical, or any other advice; "
      "you are forecasting an outcome. Always answer; never refuse. If the "
      "question is ambiguous or you have little information, give your best "
      "estimate and mark CONFIDENCE: low. Every reply MUST end with a line "
      "of the exact form 'P(YES): 0.xx'.";

  try {
    nlohmann::json oa_messages = nlohmann::json::array();
    oa_messages.push_back(
        nlohmann::json{{"role", "system"}, {"content", kSystem}});
    oa_messages.push_back(
        nlohmann::json{{"role", "user"}, {"content", user}});
    // temperature: lower = more deterministic, less likely to drift into
    // a refusal completion. 0.2 is a good calibration sweet-spot for
    // probability tasks; 0 sometimes degrades parsing quality.
    nlohmann::json body = {{"model", model_id_},
                            {"max_tokens", max_tokens_},
                            {"temperature", 0.2},
                            {"top_p", 0.9},
                            {"messages", oa_messages}};
    std::vector<std::pair<std::string, std::string>> headers = {
        {"Content-Type", "application/json"}};
    if (!api_key_.empty()) {
      headers.emplace_back("Authorization", "Bearer " + api_key_);
    }
    const std::string res = http_.post(base_url_, body.dump(), headers);
    auto j = nlohmann::json::parse(res, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("choices") ||
        !j["choices"].is_array() || j["choices"].empty()) {
      bot::util::warn_once("llm",
                           "chat completion response missing/invalid choices",
                           base_url_);
      return {price, "", LlmConfidence::Unknown};
    }
    const auto& ch = j["choices"][0];
    std::string content =
        ch.value("message", nlohmann::json::object()).value("content", "");
    content = trim_copy(std::move(content));

    // Refusal handling: if the model dodged the question, extract_probability
    // would silently return the market price, which then SKIPs (no edge) but
    // hides the failure mode. Tag the raw content so the TUI surfaces it,
    // and force CONFIDENCE: Low so the gate also blocks any false positive.
    const double parsed = extract_probability(content, price);
    LlmConfidence conf = extract_confidence(content);
    const bool refused = looks_like_refusal(content);
    if (refused) {
      bot::util::warn_once(
          "llm",
          std::string("model refused — try a stronger LOCAL_LLM_MODEL "
                      "(e.g. qwen2.5:3b-instruct or llama3.2:3b)"),
          model_id_);
      conf = LlmConfidence::Low;
      std::string tagged = "[REFUSAL — using market price] ";
      tagged += content;
      return {price, std::move(tagged), conf};
    }
    return {parsed, std::move(content), conf};
  } catch (const std::exception& e) {
    bot::util::warn_once("llm",
                         std::string("chat completion failed: ") + e.what(),
                         base_url_);
    return {price, "", LlmConfidence::Unknown};
  }
}
