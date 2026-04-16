#include "polymarket_client.hpp"

#include "util/warn_once.hpp"

#include <nlohmann/json.hpp>

#include <utility>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <sstream>
#include <string>
#include <unordered_set>

namespace {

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

std::time_t parse_iso_utc(const std::string& s_in) {
  std::string s = s_in;
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' ||
                        s.back() == '\n'))
    s.pop_back();
  if (s.size() >= 19 && s[10] == ' ') s[10] = 'T';
  // Date-only (Gamma often sets endDateIso to "YYYY-MM-DD").
  if (s.size() == 10 && s[4] == '-' && s[7] == '-') {
    std::tm tm = {};
    if (std::sscanf(s.c_str(), "%4d-%2d-%2d", &tm.tm_year, &tm.tm_mon,
                    &tm.tm_mday) == 3) {
      tm.tm_year -= 1900;
      tm.tm_mon -= 1;
      tm.tm_hour = 23;
      tm.tm_min = 59;
      tm.tm_sec = 59;
      tm.tm_isdst = 0;
#if defined(_WIN32)
      return _mkgmtime(&tm);
#else
      return timegm(&tm);
#endif
    }
  }
  if (s.size() < 19) return 0;
  std::tm tm = {};
  if (std::sscanf(s.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &tm.tm_year,
                  &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min,
                  &tm.tm_sec) != 6)
    return 0;
  tm.tm_year -= 1900;
  tm.tm_mon -= 1;
  tm.tm_isdst = 0;
#if defined(_WIN32)
  return _mkgmtime(&tm);
#else
  return timegm(&tm);
#endif
}

double parse_double_field(const nlohmann::json& j,
                          const std::vector<const char*>& keys, double dflt) {
  for (const char* k : keys) {
    if (!j.contains(k)) continue;
    if (j[k].is_number()) return j[k].get<double>();
    if (j[k].is_string()) {
      try {
        return std::stod(j[k].get<std::string>());
      } catch (...) {
      }
    }
  }
  return dflt;
}

// Pull the first non-empty string field present in `keys`. Tolerates the API
// returning a number or null in unexpected places.
std::string first_string_field(const nlohmann::json& j,
                               const std::vector<const char*>& keys) {
  for (const char* k : keys) {
    if (!j.contains(k)) continue;
    const auto& v = j[k];
    if (v.is_string()) {
      auto s = v.get<std::string>();
      if (!s.empty()) return s;
    }
  }
  return {};
}

// Pick the parent event's slug from `events[0].slug` when present. The Gamma
// /markets payload nests events as either an inline array of objects or an
// array of ids. we only use it when the entry is an object with a slug.
std::string event_slug_from_market(const nlohmann::json& m) {
  if (!m.contains("events")) return {};
  const auto& evs = m["events"];
  if (!evs.is_array() || evs.empty()) return {};
  const auto& first = evs[0];
  if (!first.is_object()) return {};
  return first_string_field(first, {"slug", "event_slug"});
}

double yes_from_outcome_prices(const nlohmann::json& m) {
  if (!m.contains("outcomePrices")) return 0.0;
  const auto& op = m["outcomePrices"];
  if (op.is_string()) {
    try {
      auto arr = nlohmann::json::parse(op.get<std::string>());
      if (arr.is_array() && !arr.empty()) {
        if (arr[0].is_string()) return std::stod(arr[0].get<std::string>());
        if (arr[0].is_number()) return arr[0].get<double>();
      }
    } catch (...) {
    }
  }
  if (op.is_array() && !op.empty()) {
    if (op[0].is_string()) {
      try {
        return std::stod(op[0].get<std::string>());
      } catch (...) {
      }
    }
    if (op[0].is_number()) return op[0].get<double>();
  }
  return 0.0;
}

}  // namespace

std::string polymarket_url(const MarketSnapshot& m) {
  // Polymarket frontend URLs are shaped:
  // https://polymarket.com/event/<event_slug> (event landing)
  // https://polymarket.com/event/<event_slug>/<slug> (sub-market)
  // https://polymarket.com/market/<slug> (single-market)
  // Prefer event_slug + slug when both are known. fall back gracefully.
  // Returning "" disables the hyperlink in the TUI rather than producing a
  // dead URL.
  if (!m.event_slug.empty() && !m.slug.empty() && m.slug != m.event_slug) {
    return "https://polymarket.com/event/" + m.event_slug + "/" + m.slug;
  }
  if (!m.event_slug.empty()) {
    return "https://polymarket.com/event/" + m.event_slug;
  }
  if (!m.slug.empty()) {
    return "https://polymarket.com/market/" + m.slug;
  }
  return {};
}

PolymarketClient::PolymarketClient(std::string base_url,
                                   std::string_view api_key,
                                   std::optional<PolymarketBuilderCreds> builder,
                                   bool use_builder_auth, int markets_limit,
                                   int markets_pages)
    : base_url_(std::move(base_url)),
      api_key_(api_key),
      builder_(std::move(builder)),
      use_builder_auth_(use_builder_auth),
      markets_limit_(markets_limit < 1 ? 200
                                        : (markets_limit > 2000 ? 2000 : markets_limit)),
      markets_pages_(markets_pages < 1 ? 1
                                       : (markets_pages > 40 ? 40 : markets_pages)) {}

std::vector<MarketSnapshot> PolymarketClient::get_active_markets(
    const MarketFilter& filter) const {
  std::vector<MarketSnapshot> out;
  std::unordered_set<std::string> seen;

  std::vector<std::pair<std::string, std::string>> headers;
  headers.emplace_back("Accept", "application/json");
  headers.emplace_back(
      "User-Agent",
      "PolymarketTradingBot/1.0 (https://github.com/; libcurl)");
  if (!api_key_.empty()) {
    headers.emplace_back("Authorization", "Bearer " + api_key_);
  }

  for (int page = 0; page < markets_pages_; ++page) {
    const int offset = page * markets_limit_;
    std::ostringstream url;
    url << base_url_;
    const char* join = (base_url_.find('?') == std::string::npos) ? "?" : "&";
    if (filter.max_ttl_seconds > 0.0) {
      const std::time_t tnow = std::time(nullptr);
      const std::time_t tmax =
          tnow + static_cast<std::time_t>(std::llround(filter.max_ttl_seconds));
      url << join << "end_date_min=" << format_iso_utc(tnow);
      join = "&";
      url << "&end_date_max=" << format_iso_utc(tmax);
      url << "&order=endDate&ascending=true";
    }
    url << join << "limit=" << markets_limit_ << "&offset=" << offset
        << "&active=true&closed=false";

    const std::string full_url = url.str();

    std::vector<std::pair<std::string, std::string>> page_headers = headers;
    if (use_builder_auth_ && builder_.has_value() &&
        builder_creds_complete(*builder_)) {
      const auto bh = polymarket_builder_headers(
          *builder_, "GET", request_path_from_url(full_url), "");
      for (const auto& h : bh) page_headers.push_back(h);
    }

    const std::string raw =
        http_get_with_retry(http_, full_url, page_headers);
    nlohmann::json root = nlohmann::json::parse(raw, nullptr, false);
    if (root.is_discarded()) {
      bot::util::warn_once("polymarket",
                           "markets list: response was not valid JSON",
                           full_url);
      break;
    }
    nlohmann::json arr = nlohmann::json::array();
    if (root.is_array()) {
      arr = root;
    } else if (root.is_object() && root.contains("markets") &&
               root["markets"].is_array()) {
      arr = root["markets"];
    } else if (root.is_object() && root.contains("data") &&
               root["data"].is_array()) {
      arr = root["data"];
    } else {
      break;
    }

    const std::size_t n = arr.size();
    if (n == 0) break;

    for (const auto& m : arr) {
      MarketSnapshot snap;
      if (m.contains("id"))
        snap.id = m["id"].is_string() ? m["id"].get<std::string>()
                                      : std::to_string(m["id"].get<int64_t>());
      else if (m.contains("conditionId"))
        snap.id = m["conditionId"].get<std::string>();
      else
        continue;

      if (seen.count(snap.id)) continue;

      snap.question = m.value("question", std::string{});
      snap.slug = first_string_field(m, {"slug", "marketSlug"});
      snap.event_slug = event_slug_from_market(m);
      snap.yes_price = yes_from_outcome_prices(m);
      if (snap.yes_price <= 0.0) {
        snap.yes_price = parse_double_field(
            m, {"bestAsk", "lastTradePrice"}, 0.0);
      }
      snap.yes_price = std::clamp(snap.yes_price, 0.0, 1.0);
      snap.no_price = 1.0 - snap.yes_price;

      // Prefer endDate (full ISO). endDateIso is often date-only and was breaking TTL.
      std::string end_s = m.value("endDate", std::string{});
      if (end_s.empty()) end_s = m.value("endDateIso", std::string{});
      if (end_s.empty()) end_s = m.value("end_date_iso", std::string{});
      snap.expires_at = parse_iso_utc(end_s);

      snap.volume = parse_double_field(m, {"volumeNum", "volume", "liquidity"},
                                         0.0);
      snap.open_interest =
          parse_double_field(m, {"openInterest", "open_interest"}, 0.0);

      if (filter.min_volume_usd > 0.0 &&
          snap.volume < filter.min_volume_usd)
        continue;
      seen.insert(snap.id);
      out.push_back(std::move(snap));
    }

    if (n < static_cast<std::size_t>(markets_limit_)) break;
  }
  return out;
}

namespace {

std::string markets_root_url(const std::string& base_url) {
  const std::size_t q = base_url.find('?');
  std::string root = q == std::string::npos ? base_url : base_url.substr(0, q);
  while (!root.empty() && root.back() == '/') root.pop_back();
  return root;
}

MarketResolution parse_resolution_json(const nlohmann::json& j) {
  // Only set `found = true` once we have successfully parsed `outcomePrices`
  // as a usable array. Previously `found` was set unconditionally on entry,
  // so callers saw "found but unresolved" for every market that had no
  // outcomePrices field yet.
  MarketResolution r;
  r.closed = j.value("closed", false);

  nlohmann::json prices;
  if (!j.contains("outcomePrices")) return r;
  const auto& op = j["outcomePrices"];
  if (op.is_string()) {
    prices = nlohmann::json::parse(op.get<std::string>(), nullptr, false);
    if (prices.is_discarded()) return r;
  } else if (op.is_array()) {
    prices = op;
  } else {
    return r;
  }
  if (!prices.is_array() || prices.empty()) return r;

  // Outcomes array is optional (for the label) , don't gate `found` on it.
  nlohmann::json outs = nlohmann::json::array();
  if (j.contains("outcomes")) {
    const auto& oc = j["outcomes"];
    if (oc.is_string()) {
      auto parsed = nlohmann::json::parse(oc.get<std::string>(), nullptr, false);
      if (!parsed.is_discarded() && parsed.is_array()) outs = parsed;
    } else if (oc.is_array()) {
      outs = oc;
    }
  }

  r.found = true;
  int win = -1;
  for (std::size_t i = 0; i < prices.size(); ++i) {
    double p = 0.0;
    if (prices[i].is_number()) {
      p = prices[i].get<double>();
    } else if (prices[i].is_string()) {
      try {
        p = std::stod(prices[i].get<std::string>());
      } catch (...) {
        // leave p = 0 and continue. a malformed entry isn't a win.
      }
    }
    if (p >= 0.995) {
      win = static_cast<int>(i);
      break;
    }
  }
  if (win < 0) return r;
  r.winning_outcome_index = win;
  const std::size_t wi = static_cast<std::size_t>(win);
  if (outs.is_array() && wi < outs.size() && outs[wi].is_string()) {
    r.winning_label = outs[wi].get<std::string>();
  }
  return r;
}

}  // namespace

std::optional<MarketResolution> PolymarketClient::get_market_resolution(
    const std::string& market_id) const {
  std::ostringstream url;
  url << markets_root_url(base_url_) << '/' << market_id;

  const std::string full_url = url.str();

  std::vector<std::pair<std::string, std::string>> headers;
  headers.emplace_back("Accept", "application/json");
  headers.emplace_back(
      "User-Agent",
      "PolymarketTradingBot/1.0 (https://github.com/; libcurl)");
  if (!api_key_.empty()) {
    headers.emplace_back("Authorization", "Bearer " + api_key_);
  }
  if (use_builder_auth_ && builder_.has_value() &&
      builder_creds_complete(*builder_)) {
    const auto bh = polymarket_builder_headers(
        *builder_, "GET", request_path_from_url(full_url), "");
    for (const auto& h : bh) headers.push_back(h);
  }

  std::string raw;
  try {
    raw = http_get_with_retry(http_, full_url, headers);
  } catch (const std::exception& e) {
    bot::util::warn_once("polymarket",
                         std::string("resolution fetch failed: ") + e.what(),
                         market_id);
    return std::nullopt;
  }

  nlohmann::json j = nlohmann::json::parse(raw, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    bot::util::warn_once("polymarket", "resolution JSON was not an object",
                         market_id);
    return std::nullopt;
  }
  return parse_resolution_json(j);
}
