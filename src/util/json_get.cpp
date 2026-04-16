#include "util/json_get.hpp"

#include <cerrno>
#include <cstdlib>

namespace bot::util {

namespace {

const nlohmann::json* lookup(const nlohmann::json& j, std::string_view key) {
  if (!j.is_object()) return nullptr;
  const std::string k(key);
  auto it = j.find(k);
  if (it == j.end()) return nullptr;
  if (it->is_null()) return nullptr;
  return &*it;
}

double parse_double_locale_safe(const std::string& s, bool& ok) {
  ok = false;
  if (s.empty()) return 0.0;
  errno = 0;
  char* end = nullptr;
  const double v = std::strtod(s.c_str(), &end);
  if (errno != 0 || end == s.c_str()) return 0.0;
  while (end && *end == ' ') ++end;
  if (end && *end != '\0') return 0.0;
  ok = true;
  return v;
}

}  // namespace

double json_get_double(const nlohmann::json& j, std::string_view key,
                       double dflt) {
  const auto* v = lookup(j, key);
  if (!v) return dflt;
  if (v->is_number()) return v->get<double>();
  if (v->is_string()) {
    bool ok = false;
    const double parsed = parse_double_locale_safe(v->get<std::string>(), ok);
    if (ok) return parsed;
  }
  return dflt;
}

std::int64_t json_get_i64(const nlohmann::json& j, std::string_view key,
                          std::int64_t dflt) {
  const auto* v = lookup(j, key);
  if (!v) return dflt;
  if (v->is_number_integer()) return v->get<std::int64_t>();
  if (v->is_number_float()) {
    const double d = v->get<double>();
    return static_cast<std::int64_t>(d);
  }
  if (v->is_string()) {
    errno = 0;
    const std::string s = v->get<std::string>();
    char* end = nullptr;
    const long long parsed = std::strtoll(s.c_str(), &end, 10);
    if (errno == 0 && end && *end == '\0')
      return static_cast<std::int64_t>(parsed);
  }
  return dflt;
}

std::string json_get_string(const nlohmann::json& j, std::string_view key,
                            std::string_view dflt) {
  const auto* v = lookup(j, key);
  if (!v) return std::string(dflt);
  if (v->is_string()) return v->get<std::string>();
  if (v->is_number_integer())
    return std::to_string(v->get<std::int64_t>());
  if (v->is_number_float()) return std::to_string(v->get<double>());
  if (v->is_boolean()) return v->get<bool>() ? "true" : "false";
  return std::string(dflt);
}

bool json_get_bool(const nlohmann::json& j, std::string_view key, bool dflt) {
  const auto* v = lookup(j, key);
  if (!v) return dflt;
  if (v->is_boolean()) return v->get<bool>();
  if (v->is_number_integer()) return v->get<std::int64_t>() != 0;
  if (v->is_string()) {
    const std::string s = v->get<std::string>();
    if (s == "true" || s == "1" || s == "yes" || s == "TRUE" || s == "True")
      return true;
    if (s == "false" || s == "0" || s == "no" || s == "FALSE" || s == "False")
      return false;
  }
  return dflt;
}

}  // namespace bot::util
