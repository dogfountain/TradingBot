#pragma once

#include <string>
#include <string_view>

namespace bot::util {

// Emit `msg` to std::cerr prefixed with "[category] " the FIRST time a given
// (category, key) pair is reported. Subsequent calls with the same pair are
// silently dropped so transient upstream failures (e.g. Binance outage) don't
// spam the log every poll.
//
// `key` defaults to the category, which is the right grain for "this class of
// error happened at least once." Pass a distinct key (e.g. a market id) to
// get one warning per key.
//
// Thread-safe.
void warn_once(std::string_view category, std::string_view msg,
               std::string_view key = {});

// Test helper: reset the internal dedup state so tests can observe fresh
// warnings across cases.
void reset_warn_once_state_for_testing();

}  // namespace bot::util
