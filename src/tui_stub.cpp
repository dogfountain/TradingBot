#include "tui.hpp"

#include <string_view>

void tui_push_log(TuiShared*, const MarketSnapshot&, double, double, bool, bool,
                  const Decision&, double, std::string_view, std::string_view) {}

void tui_set_poll_error(TuiShared*, const std::string&) {}

void tui_clear_poll_error(TuiShared*) {}

void tui_on_poll_started(TuiShared*, size_t) {}

void tui_set_scan_summary(TuiShared*, std::string) {}

void tui_set_buy_outcomes(TuiShared*, BuyOutcomeHud) {}

void tui_set_polymarket_ping(TuiShared*, bool, int) {}

void tui_set_binance_ping(TuiShared*, bool, bool, int) {}

void tui_begin_poll_iteration(TuiShared*) {}

void tui_begin_poll_sleep(TuiShared*, int) {}

void run_tui(TuiShared&, std::atomic<bool>&) {}

void tui_on_sigint() {}
