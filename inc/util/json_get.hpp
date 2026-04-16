#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace bot::util {

/**
 * Non-throwing typed accessors for `nlohmann::json`. Prefer these to
 * `j[key].get<T>()` in hot paths: they return the default on missing key,
 * wrong type, or numeric string parse failure. JSON is an untrusted wire
 * format , never let a malformed market quote throw out of the poll loop.
 *
 * For numeric types we additionally tolerate string-encoded numbers because
 * upstream APIs (notably Polymarket Gamma + Binance tickers) are inconsistent
 * about quoting floats.
 */
double json_get_double(const nlohmann::json& j, std::string_view key,
                       double dflt);
std::int64_t json_get_i64(const nlohmann::json& j, std::string_view key,
                          std::int64_t dflt);
std::string json_get_string(const nlohmann::json& j, std::string_view key,
                            std::string_view dflt);
bool json_get_bool(const nlohmann::json& j, std::string_view key, bool dflt);

}  // namespace bot::util
