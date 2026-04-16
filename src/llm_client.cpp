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
                              const std::string& buy_memory_prefix) {
  std::ostringstream o;
  o << std::fixed;
  if (!buy_memory_prefix.empty()) {
    o << buy_memory_prefix << "\n\n";
  }
  o << "You estimate the probability that a prediction-market YES outcome "
       "resolves TRUE (wins).\n\n"
       "Use every field below. Time-to-resolution and liquidity affect how "
       "much weight to put on the current order-book prices versus fundamentals.\n"
       "YES and NO are complementary outcomes; YES price + NO price should be "
       "near 1 before fees.\n\n"
       "--- Market ---\n"
       "market_id: "
    << m.id
    << "\n"
       "question: "
    << m.question
    << "\n\n"
       "--- Timing (UTC) ---\n"
       "signal_time_utc: "
    << format_iso_utc(now_utc) << "\n";
  if (m.expires_at > 0) {
    o << "resolution_end_utc: " << format_iso_utc(m.expires_at) << "\n";
    const double ttl =
        static_cast<double>(m.expires_at) - static_cast<double>(now_utc);
    o << "seconds_to_resolution: " << static_cast<std::int64_t>(ttl) << "\n";
  } else {
    o << "resolution_end_utc: (unknown)\n"
         "seconds_to_resolution: (unknown)\n";
  }
  o << "\n--- Prices (0–1 scale) ---\n"
       "yes_price (implied P(YES)): "
    << std::setprecision(6) << m.yes_price
    << "\n"
       "no_price (implied P(NO)): " << std::setprecision(6) << m.no_price
    << "\n";
  {
    const double sum = m.yes_price + m.no_price;
    const double spread = 1.0 - sum;
    o << "yes_plus_no: " << std::setprecision(6) << sum
      << "  (spread_vs_par: " << std::setprecision(6) << spread << ")\n";
  }
  o << "\n--- Activity (Gamma / snapshot) ---\n"
       "volume_usd: " << std::setprecision(2) << m.volume
    << "\n"
       "open_interest_usd: " << std::setprecision(2) << m.open_interest
    << "\n\n"
       "--- Binance spot (public 24h ticker, USDT) ---\n";
  if (spot.has_data) {
    o << "symbol: " << spot.symbol << "\nlast_price_usdt: "
      << std::setprecision(8) << spot.last_price_usdt
      << "\nchange_24h_pct: " << std::setprecision(4) << spot.change_24h_pct
      << "\nquote_volume_24h_usdt: " << std::setprecision(2)
      << spot.quote_volume_24h_usdt << "\n\n";
  } else {
    o << "(no mapped symbol from question keywords, fetch failed, or "
         "Binance spot disabled)\n\n";
  }
  o << "--- Answer format ---\n"
       "Reply using exactly this structure and these section headers "
       "(ALL CAPS, as written):\n\n"
       "AGREE_WITH_YES:\n"
       "- List bullet points: factors that support YES resolving TRUE "
       "(e.g. order book vs Binance, momentum, time left, liquidity).\n"
       "- At least one line starting with \"- \"; use \"- (none)\" if nothing "
       "supports YES.\n\n"
       "AGAINST_YES:\n"
       "- List bullet points: factors that argue against YES or favor NO.\n"
       "- At least one line starting with \"- \"; use \"- (none)\" if nothing "
       "argues against YES.\n\n"
       "SENTIMENT: one word only — bullish, bearish, neutral, or mixed "
       "(your overall lean on whether YES is attractive relative to the "
       "current yes_price).\n\n"
       "CONFIDENCE: one word only — high, medium, or low (how reliable your "
       "P(YES) calibration is for this specific market).\n\n"
       "P(YES): Put a single decimal between 0 and 1 on this line after the "
       "colon, e.g. P(YES): 0.47\n"
       "The P(YES): line must be the last non-empty line of your reply.";
  return o.str();
}

}  // namespace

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
  // without leading 0; icase; tolerate markdown around tokens.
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
      model_id_(std::move(model_id)) {}

LlmEstimate LLMClient::estimate_probability(const MarketSnapshot& market,
                                            std::time_t now_utc,
                                            const SpotPriceContext& spot,
                                            const std::string& buy_memory) {
  const std::string user =
      build_rich_prompt(market, now_utc, spot, buy_memory);
  const double price = market.yes_price;

  try {
    nlohmann::json oa_messages = nlohmann::json::array();
    oa_messages.push_back(
        nlohmann::json{{"role", "user"}, {"content", user}});
    nlohmann::json body = {{"model", model_id_},
                            {"max_tokens", 512},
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
    return {extract_probability(content, price), content,
            extract_confidence(content)};
  } catch (const std::exception& e) {
    bot::util::warn_once("llm",
                         std::string("chat completion failed: ") + e.what(),
                         base_url_);
    return {price, "", LlmConfidence::Unknown};
  }
}
