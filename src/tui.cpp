#include "tui.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string_view>
#include <thread>

#include <ftxui/component/component.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/component/mouse.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/box.hpp>

namespace {

ftxui::ScreenInteractive* g_active_screen = nullptr;

void tui_request_redraw() {
  if (!g_active_screen) return;
  /** Worker thread updates TuiShared; FTXUI must be nudged to rerun the Renderer. */
  g_active_screen->PostEvent(ftxui::Event::Custom);
  g_active_screen->RequestAnimationFrame();
}

std::string format_time(std::time_t t, const char* fmt, bool utc) {
  std::tm tm{};
#if defined(_WIN32)
  if (utc)
    gmtime_s(&tm, &t);
  else
    localtime_s(&tm, &t);
#else
  if (utc)
    gmtime_r(&t, &tm);
  else
    localtime_r(&t, &tm);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), fmt, &tm);
  return buf;
}

std::string fmt_ts(std::time_t ts) { return format_time(ts, "%m-%d %H:%M:%S", true); }
std::string fmt_now_local() { return format_time(std::time(nullptr), "%H:%M:%S", false); }

std::string fmt_double(double x, int nd) {
  std::ostringstream o;
  o << std::fixed << std::setprecision(nd) << x;
  return o.str();
}

/** Short win-rate string for the top bar (always visible). */
std::string win_rate_compact(const BuyOutcomeHud& oc) {
  if (!oc.tracked) return "OFF (TRACK_BUY_OUTCOMES=0)";
  std::ostringstream o;
  o << std::fixed;
  if (oc.resolved > 0) {
    o << fmt_double(100.0 * static_cast<double>(oc.wins) /
                        static_cast<double>(oc.resolved),
                    1)
      << "% (" << oc.wins << "/" << oc.resolved << ")";
  } else {
    o << "— (0 resolved)";
  }
  o << "  ·  Q" << oc.pending;
  return o.str();
}

std::string trunc_q(std::string q, size_t max_len) {
  if (q.size() <= max_len) return q;
  if (max_len <= 3) return q.substr(0, max_len);
  return q.substr(0, max_len - 3) + "...";
}

std::string normalize_llm_reply(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '\r') {
      if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
      out += '\n';
    } else
      out += (c == '\t') ? ' ' : c;
  }
  return out;
}

ftxui::Color rgb(int r, int g, int b) {
  return ftxui::Color::RGB(static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                           static_cast<uint8_t>(b));
}

ftxui::Color semantic_act_color(std::string_view act) {
  using namespace ftxui;
  if (act == "BUY") return rgb(120, 226, 168);
  if (act.size() >= 4 && act.compare(0, 4, "SKIP") == 0) return Color::Red;
  return rgb(200, 200, 210);
}

ftxui::Element llm_log_block(std::string_view act, const std::string& market_id,
                             const std::string& question, const std::string& llm) {
  using namespace ftxui;
  const Color c = semantic_act_color(act);
  const Color market_c = rgb(125, 95, 255);
  const std::string prefix = std::string("[") + std::string(act) + "] ";
  const std::string cont_indent(prefix.size(), ' ');
  std::vector<Element> top;
  if (!market_id.empty()) top.push_back(text(std::string("mkt ") + market_id) | color(market_c));
  top.push_back(paragraph(question.empty() ? std::string("—") : question) | color(market_c));
  std::vector<Element> blocks;
  if (llm.empty()) {
    blocks.push_back(text(prefix + "—") | color(c));
  } else {
    std::istringstream iss(llm);
    std::string line;
    bool first = true;
    while (std::getline(iss, line)) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      blocks.push_back(paragraph((first ? prefix : cont_indent) + line) | color(c) | flex);
      first = false;
    }
    if (blocks.empty()) blocks.push_back(text(prefix + "—") | color(c));
  }
  top.push_back(vbox(std::move(blocks)));
  return vbox(std::move(top));
}

ftxui::Color purple_ms() { return rgb(180, 130, 255); }

/** Polymarket: Success 20ms (green / purple) or Failure (red), or — before first poll. */
ftxui::Element api_polymarket_row(bool got, bool ok, int ms) {
  using namespace ftxui;
  auto label = text("Polymarket: ") | dim;
  if (!got) return hbox({label, text("—") | dim});
  if (ok)
    return hbox({label, text("Success ") | color(Color::Green),
                   text(std::to_string(ms) + "ms") | color(purple_ms())});
  return hbox({label, text("Failure") | color(Color::Red)});
}

/** Binance: off / — / Success Nms / Failure */
ftxui::Element api_binance_row(bool cfg_on, bool got, bool ok, int ms) {
  using namespace ftxui;
  auto label = text("Binance: ") | dim;
  if (!cfg_on) return hbox({label, text("off") | dim});
  if (!got) return hbox({label, text("—") | dim});
  if (ok)
    return hbox({label, text("Success ") | color(Color::Green),
                   text(std::to_string(ms) + "ms") | color(purple_ms())});
  return hbox({label, text("Failure") | color(Color::Red)});
}

/** Sleep: countdown to next fetch. Work: elapsed since iteration start (sub-second). */
ftxui::Element api_poll_timer_row(bool in_sleep,
                                  std::chrono::steady_clock::time_point deadline,
                                  bool work_started,
                                  std::chrono::steady_clock::time_point work_start,
                                  int interval_sec) {
  using namespace ftxui;
  const auto now = std::chrono::steady_clock::now();
  auto label = text("Poll: ") | dim;
  if (in_sleep) {
    long long rem_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
    if (rem_ms < 0) rem_ms = 0;
    const long long rem_s = rem_ms / 1000;
    const int frac = static_cast<int>((rem_ms % 1000) / 100);
    return hbox({label, text("sleep ") | dim,
                 text(std::to_string(rem_s) + "." + std::to_string(frac)) | color(purple_ms()),
                 text("s  → next fetch  ·  ") | dim, text(std::to_string(interval_sec) + "s") | dim,
                 text(" interval") | dim});
  }
  if (!work_started) return hbox({label, text("—") | dim});
  const long long active_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(now - work_start).count();
  const long long s = active_ms / 1000;
  const int ms = static_cast<int>(active_ms % 1000);
  return hbox({label, text("working ") | dim,
                 text(std::to_string(s) + "." + std::to_string(ms / 100)) | color(purple_ms()),
                 text("s  (fetch + LLM + exec)") | dim});
}

ftxui::Element tbl_cell(const std::string& s, int min_w) {
  using namespace ftxui;
  return text(s) | size(WIDTH, GREATER_THAN, min_w);
}

template <typename T>
void push_trim(std::vector<T>& v, size_t cap, T x) {
  v.push_back(std::move(x));
  if (v.size() > cap) v.erase(v.begin(), v.begin() + (v.size() - cap));
}

}  // namespace

void tui_push_log(TuiShared* tui, const MarketSnapshot& market, double price,
                  double p, bool cache_hit, bool filter_passed,
                  const Decision& decision, double ttl_sec,
                  std::string_view llm_reply, std::string_view skip_reason) {
  if (!tui) return;
  const char* act = "SKIP";
  if (decision.action == Decision::Action::BUY) act = "BUY";
  else if (skip_reason == "gate") act = "SKIP_GATE";
  TuiUiRow row;
  row.market_id = market.id;
  row.t = fmt_ts(decision.timestamp);
  row.act = act;
  row.price = fmt_double(price, 3);
  row.p = fmt_double(p, 3);
  row.ev = fmt_double(decision.ev, 4);
  if (ttl_sec < 0.0) {
    row.ttl = "—";
  } else {
    const int s = static_cast<int>(ttl_sec + 0.5);
    if (s >= 3600)
      row.ttl = std::to_string(s / 3600) + "h" + std::to_string((s % 3600) / 60) + "m";
    else if (s >= 60)
      row.ttl = std::to_string(s / 60) + "m" + std::to_string(s % 60) + "s";
    else
      row.ttl = std::to_string(s) + "s";
  }
  row.q = market.question;
  std::string s = normalize_llm_reply(llm_reply);
  if (!skip_reason.empty()) s = std::string("[") + std::string(skip_reason) + "]\n" + s;
  if (s.empty()) s = "—";
  constexpr size_t kMax = 256 * 1024;
  if (s.size() > kMax) s.resize(kMax);
  row.llm = std::move(s);
  std::lock_guard<std::mutex> lock(tui->mu);
  push_trim(tui->recent, TuiShared::kMaxRecent, std::move(row));
  (void)cache_hit;
  (void)filter_passed;
}

void tui_set_poll_error(TuiShared* tui, const std::string& err) {
  if (!tui) return;
  std::lock_guard<std::mutex> lock(tui->mu);
  tui->poll_ok = false;
  tui->poll_error = err;
}

void tui_clear_poll_error(TuiShared* tui) {
  if (!tui) return;
  std::lock_guard<std::mutex> lock(tui->mu);
  tui->poll_ok = true;
  tui->poll_error.clear();
}

void tui_on_poll_started(TuiShared* tui, size_t market_count) {
  if (!tui) return;
  {
    std::lock_guard<std::mutex> lock(tui->mu);
    ++tui->poll_seq;
    tui->last_poll_at = std::time(nullptr);
    tui->last_market_count = market_count;
  }
  tui_request_redraw();
}

void tui_set_scan_summary(TuiShared* tui, std::string line) {
  if (!tui) return;
  std::lock_guard<std::mutex> lock(tui->mu);
  tui->scan_summary_line = std::move(line);
}

void tui_set_buy_outcomes(TuiShared* tui, BuyOutcomeHud hud) {
  if (!tui) return;
  std::lock_guard<std::mutex> lock(tui->mu);
  tui->buy_outcomes = std::move(hud);
}

void tui_set_polymarket_ping(TuiShared* tui, bool ok, int latency_ms) {
  if (!tui) return;
  {
    std::lock_guard<std::mutex> lock(tui->mu);
    tui->api_polymarket_got = true;
    tui->api_polymarket_ok = ok;
    tui->api_polymarket_ms = latency_ms;
  }
  tui_request_redraw();
}

void tui_set_binance_ping(TuiShared* tui, bool enabled, bool ok, int latency_ms) {
  if (!tui) return;
  {
    std::lock_guard<std::mutex> lock(tui->mu);
    tui->api_binance_cfg_on = enabled;
    if (!enabled) {
      tui->api_binance_got = false;
      tui->api_binance_ok = false;
      tui->api_binance_ms = 0;
    } else {
      tui->api_binance_got = true;
      tui->api_binance_ok = ok;
      tui->api_binance_ms = latency_ms;
    }
  }
  tui_request_redraw();
}

void tui_begin_poll_iteration(TuiShared* tui) {
  if (!tui) return;
  {
    std::lock_guard<std::mutex> lock(tui->mu);
    tui->poll_in_sleep = false;
    tui->poll_work_started = true;
    tui->poll_work_start = std::chrono::steady_clock::now();
  }
  tui_request_redraw();
}

void tui_begin_poll_sleep(TuiShared* tui, int poll_sec) {
  if (!tui) return;
  {
    std::lock_guard<std::mutex> lock(tui->mu);
    using namespace std::chrono;
    tui->poll_in_sleep = true;
    tui->poll_work_started = false;
    tui->next_poll_deadline = steady_clock::now() + seconds(poll_sec);
  }
  tui_request_redraw();
}

void tui_on_sigint() {
  if (g_active_screen) g_active_screen->Exit();
}

void run_tui(TuiShared& state, std::atomic<bool>& g_run) {
  using namespace ftxui;
  auto screen = ScreenInteractive::Fullscreen();
  g_active_screen = &screen;
  screen.TrackMouse(true);
  Box box_signals, box_llm;

  std::thread tick([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    while (g_run.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      screen.PostEvent(Event::Custom);
      screen.RequestAnimationFrame();
    }
  });

  auto cmp = Renderer([&] {
    using namespace ftxui;
    std::vector<TuiUiRow> rows;
    std::string poll_err, log_path;
    std::string llm_banner, scan_summary_line;
    BuyOutcomeHud oc{};
    bool poll_ok = true, follow_tail = true;
    int poll_sec = 10, scroll_top = 0;
    uint64_t poll_seq = 0;
    std::time_t last_poll_at = 0;
    size_t last_market_count = 0;
    bool api_poly_got = false, api_poly_ok = false;
    int api_poly_ms = 0;
    bool api_bin_cfg = true, api_bin_got = false, api_bin_ok = false;
    int api_bin_ms = 0;
    bool poll_in_sleep = false;
    std::chrono::steady_clock::time_point next_poll_dl{};
    bool poll_work_started = false;
    std::chrono::steady_clock::time_point poll_work_start{};
    {
      std::lock_guard<std::mutex> lock(state.mu);
      rows = state.recent;
      poll_err = state.poll_error;
      poll_ok = state.poll_ok;
      log_path = state.log_path;
      poll_sec = state.poll_sec;
      llm_banner = state.llm_banner;
      poll_seq = state.poll_seq;
      last_poll_at = state.last_poll_at;
      last_market_count = state.last_market_count;
      follow_tail = state.mid_follow_tail;
      scroll_top = state.mid_scroll_top;
      scan_summary_line = state.scan_summary_line;
      oc = state.buy_outcomes;
      api_poly_got = state.api_polymarket_got;
      api_poly_ok = state.api_polymarket_ok;
      api_poly_ms = state.api_polymarket_ms;
      api_bin_cfg = state.api_binance_cfg_on;
      api_bin_got = state.api_binance_got;
      api_bin_ok = state.api_binance_ok;
      api_bin_ms = state.api_binance_ms;
      poll_in_sleep = state.poll_in_sleep;
      next_poll_dl = state.next_poll_deadline;
      poll_work_started = state.poll_work_started;
      poll_work_start = state.poll_work_start;
    }

    int buys = 0, skips = 0;
    for (const auto& r : rows) {
      if (r.act == "BUY")
        ++buys;
      else
        ++skips;
    }
    double last_ev = 0.0;
    if (!rows.empty()) last_ev = std::strtod(rows.back().ev.c_str(), nullptr);
    const int n = static_cast<int>(rows.size());
    const int term_h = screen.dimy();
    const int term_w = screen.dimx();
    /** Main strip: one height for all columns so borders align (top bar 3 lines + footer 1). */
    constexpr int kTopBarLines = 3;
    constexpr int kFooterLines = 1;
    const int h_main = std::max(8, term_h - kTopBarLines - kFooterLines);
    /** Right spark column; main column = rest (stats strip + signals + detail — no skinny sidebar). */
    const int w_spark =
        std::clamp(term_w * 15 / 100, 22, std::max(22, term_w / 3));
    const int mid_text_w = std::max(48, term_w - w_spark - 6);
    /** Reserve vertical space for summary strip so table/detail stay usable. */
    constexpr int kStatsStripLines = 10;
    const int h_for_tables = std::max(6, h_main - kStatsStripLines);
    const int pane_h0 = std::max(4, h_for_tables / 2);
    const int pane_h1 = std::max(4, h_for_tables - pane_h0);
    const int max_visible =
        std::max(2, std::min(pane_h0, pane_h1) - 4);  // leave room for window chrome
    const int max_start = std::max(0, n - max_visible);
    int st = follow_tail ? max_start : std::max(0, std::min(scroll_top, max_start));
    {
      std::lock_guard<std::mutex> lock(state.mu);
      state.mid_scroll_top = st;
      state.mid_last_max_visible = max_visible;
    }
    const size_t start = static_cast<size_t>(st);
    const size_t end = std::min(rows.size(), start + static_cast<size_t>(max_visible));

    const bool llm_off = llm_banner.size() >= 8 && llm_banner.compare(0, 8, "LLM: OFF") == 0;
    const std::string poll_line =
        "poll #" + std::to_string(poll_seq) + "  " +
        (last_poll_at ? fmt_ts(last_poll_at) : std::string("--")) + "  " +
        std::to_string(last_market_count) + " mkts";

    std::string outcome_line;
    std::string outcome_exec_line;
    if (oc.tracked) {
      std::ostringstream ow;
      ow << "Win rate (all-time): ";
      if (oc.resolved > 0) {
        const double pct_all = 100.0 * static_cast<double>(oc.wins) /
                               static_cast<double>(oc.resolved);
        ow << fmt_double(pct_all, 1) << "%  (" << oc.wins << " wins / "
           << oc.resolved << " resolved)";
      } else {
        ow << "—  (no resolved markets yet)";
      }
      if (oc.recent_n > 0) {
        const double pct_r =
            100.0 * static_cast<double>(oc.recent_wins) /
            static_cast<double>(oc.recent_n);
        ow << "  ·  Win rate (rolling, last " << oc.recent_n << "): "
           << fmt_double(pct_r, 1) << "%";
      }
      ow << "  ·  Pending queue: " << oc.pending;
      outcome_line = ow.str();
      outcome_exec_line = oc.exec_line;
    } else {
      outcome_line =
          "Win rate: not tracked — set TRACK_BUY_OUTCOMES=1 (or outcomes disabled)";
    }

    const std::string line_llm_poll =
        (llm_banner.empty() ? std::string("—") : std::string(llm_banner)) + "  ·  " +
        poll_line;
    const std::string line_rows =
        "rows (view) " + std::to_string(n) +
        (n > 0 ? "  [" + std::to_string(st + 1) + "–" +
                       std::to_string(static_cast<int>(end)) + "]"
               : "") +
        "  ·  B/S " + std::to_string(buys) + "/" + std::to_string(skips) +
        "  ·  EV " + fmt_double(last_ev, 4);

    Element stats_strip = vbox({
        text(trunc_q(line_llm_poll, static_cast<size_t>(mid_text_w))) |
            color(llm_off ? Color::Red : rgb(120, 226, 168)),
        scan_summary_line.empty()
            ? text("")
            : text(trunc_q(std::string(scan_summary_line),
                           static_cast<size_t>(mid_text_w))) |
                  color(rgb(180, 220, 200)),
        text(trunc_q(line_rows, static_cast<size_t>(mid_text_w))) |
            color(rgb(63, 220, 238)),
        text(trunc_q(outcome_line, static_cast<size_t>(mid_text_w))) |
            color(oc.tracked ? rgb(180, 200, 255) : Color::GrayDark),
        outcome_exec_line.empty()
            ? text("")
            : text(trunc_q(outcome_exec_line, static_cast<size_t>(mid_text_w))) |
                  color(rgb(255, 200, 120)),
    });
    if (!poll_ok && !poll_err.empty())
      stats_strip = vbox({stats_strip, text(trunc_q(std::string("fetch: ") + poll_err,
                                                    static_cast<size_t>(mid_text_w))) |
                                     color(Color::Red)});
    stats_strip = stats_strip | bgcolor(rgb(13, 16, 22));

    std::vector<Element> table_rows, llm_rows_el;
    table_rows.push_back(
        hbox({tbl_cell("Time", 17) | bold, tbl_cell("Act", 10) | bold,
              tbl_cell("Px", 7) | bold, tbl_cell("p", 7) | bold,
              tbl_cell("EV", 8) | bold, tbl_cell("TTL", 10) | bold,
              text("Question") | flex | bold}));
    if (rows.empty()) {
      llm_rows_el.push_back(text("(no signals yet)") | dim);
    } else {
      for (size_t i = start; i < end; ++i) {
        const auto& r = rows[i];
        table_rows.push_back(
            hbox({tbl_cell(r.t, 17), tbl_cell(r.act, 10), tbl_cell(r.price, 7),
                  tbl_cell(r.p, 7), tbl_cell(r.ev, 8), tbl_cell(r.ttl, 10),
                  text(trunc_q(r.q, 64)) | flex}) |
            color(semantic_act_color(r.act)));
        llm_rows_el.push_back(llm_log_block(r.act, r.market_id, r.q, r.llm));
      }
    }
    Element table_body = vbox(std::move(table_rows));
    Element llm_body = vbox(std::move(llm_rows_el));

    Element api_panel = vbox({
        api_polymarket_row(api_poly_got, api_poly_ok, api_poly_ms),
        api_binance_row(api_bin_cfg, api_bin_got, api_bin_ok, api_bin_ms),
        separator() | dim,
        api_poll_timer_row(poll_in_sleep, next_poll_dl, poll_work_started,
                           poll_work_start, poll_sec),
        filler(),
    });

    Element mid = vbox({
        stats_strip,
        separator() | dim,
        window(text(" Recent signals ") | bold | color(rgb(125, 95, 255)),
               yframe(table_body) | reflect(box_signals)) |
            size(HEIGHT, EQUAL, pane_h0) | flex,
        window(text(" Detail (LLM) ") | bold | color(rgb(125, 95, 255)),
               yframe(llm_body) | reflect(box_llm)) |
            size(HEIGHT, EQUAL, pane_h1) | flex,
    }) | flex | size(HEIGHT, EQUAL, h_main);
    Element right =
        window(text(" API ") | bold | color(rgb(38, 201, 255)), api_panel) |
        size(WIDTH, EQUAL, w_spark) | size(HEIGHT, EQUAL, h_main);

    const std::string wr_top = win_rate_compact(oc);
    const size_t wr_max = static_cast<size_t>(std::max(24, term_w / 2));
    Element top_bar =
        vbox({
            hbox({text(" ● TradingBot ") | bold | color(rgb(38, 201, 255)),
                  text(" terminal monitor ") | dim, filler(), text(" clock ") | dim,
                  text(fmt_now_local()) | color(rgb(139, 213, 255)),
                  text("  q quit ") | dim}) |
                bgcolor(rgb(13, 17, 24)),
            text(std::string(std::max(1, term_w), '=')) | dim | color(rgb(26, 106, 138)),
            hbox({text(" log ") | dim, text(log_path) | color(rgb(139, 213, 255)),
                  filler(),
                  text("Win rate ") | bold | color(rgb(200, 200, 200)),
                  text(trunc_q(wr_top, wr_max)) | color(rgb(255, 220, 130)),
                  filler(), text(" poll ") | dim,
                  text(std::to_string(poll_sec) + "s") | dim}),
        }) |
        bgcolor(rgb(10, 13, 18));

    return vbox({top_bar, hbox({mid | flex, right}) | flex,
                 hbox({filler(),
                       text(" scroll: PgUp/PgDn or wheel (trackpad may need iTerm2) · q quit ") |
                           dim,
                       filler()}) |
                     bgcolor(rgb(13, 17, 24))}) |
           bgcolor(rgb(15, 17, 21));
  });

  cmp = CatchEvent(cmp, [&](Event e) {
    if (e == Event::Character('q') || e == Event::Escape) {
      g_run = false;
      screen.Exit();
      return true;
    }
    auto apply_scroll = [&](int delta) {
      std::lock_guard<std::mutex> lock(state.mu);
      const int n = static_cast<int>(state.recent.size());
      const int mxv = std::max(1, state.mid_last_max_visible);
      const int mx = std::max(0, n - mxv);
      state.mid_scroll_top = std::max(0, std::min(state.mid_scroll_top + delta, mx));
      state.mid_follow_tail = (state.mid_scroll_top >= mx);
    };
    if (e.is_mouse()) {
      const auto& m = e.mouse();
      if (m.button != Mouse::WheelUp && m.button != Mouse::WheelDown) return false;
      const int dimy = screen.dimy(), dimx = screen.dimx();
      const int w_spark_e =
          std::clamp(dimx * 15 / 100, 22, std::max(22, dimx / 3));
      const int mid_right = dimx - w_spark_e;
      const bool in_mid =
          m.x >= 0 && m.x < mid_right && m.y >= 2 && m.y < dimy - 1;
      if (!(box_signals.Contain(m.x, m.y) || box_llm.Contain(m.x, m.y) || in_mid))
        return false;
      apply_scroll(m.button == Mouse::WheelUp ? -3 : 3);
      return true;
    }
    if (e == Event::PageUp || e == Event::PageDown) {
      int page = 1;
      {
        std::lock_guard<std::mutex> lock(state.mu);
        page = std::max(1, state.mid_last_max_visible);
      }
      apply_scroll(e == Event::PageUp ? -page : page);
      return true;
    }
    if (e == Event::ArrowUp || e == Event::ArrowDown) {
      apply_scroll(e == Event::ArrowUp ? -1 : 1);
      return true;
    }
    if (e == Event::Home) {
      std::lock_guard<std::mutex> lock(state.mu);
      state.mid_scroll_top = 0;
      state.mid_follow_tail = false;
      return true;
    }
    if (e == Event::End) {
      std::lock_guard<std::mutex> lock(state.mu);
      const int n = static_cast<int>(state.recent.size());
      const int mxv = std::max(1, state.mid_last_max_visible);
      state.mid_scroll_top = std::max(0, n - mxv);
      state.mid_follow_tail = true;
      return true;
    }
    return false;
  });

  // RAII guard: even if Loop throws, we must clear g_active_screen, flip
  // g_run, and join the tick thread — otherwise the signal handler still
  // holds a stale pointer and the tick thread writes to a dangling screen.
  struct Cleanup {
    std::atomic<bool>* run;
    std::thread* tick;
    ~Cleanup() {
      if (run) run->store(false);
      g_active_screen = nullptr;
      if (tick && tick->joinable()) tick->join();
    }
  } cleanup{&g_run, &tick};

  try {
    screen.Loop(cmp);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "[tui] unhandled exception in screen loop: %s\n",
                 e.what());
  } catch (...) {
    std::fprintf(stderr, "[tui] unhandled non-std exception in screen loop\n");
  }
}
