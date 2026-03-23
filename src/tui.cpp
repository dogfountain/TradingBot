#include "tui.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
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

#include <nlohmann/json.hpp>

namespace {

ftxui::ScreenInteractive* g_active_screen = nullptr;

std::string fmt_ts(std::time_t ts) {
  std::tm tm_buf{};
#if defined(_WIN32)
  gmtime_s(&tm_buf, &ts);
#else
  gmtime_r(&ts, &tm_buf);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%m-%d %H:%M:%S", &tm_buf);
  return buf;
}

/** Local wall clock — proves the TUI redraws (should tick every ~200ms). */
std::string fmt_now_local() {
  std::time_t t = std::time(nullptr);
  std::tm tm_buf{};
#if defined(_WIN32)
  localtime_s(&tm_buf, &t);
#else
  localtime_r(&t, &tm_buf);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%H:%M:%S", &tm_buf);
  return std::string(buf);
}

std::string fmt_double(double x, int nd) {
  std::ostringstream o;
  o << std::fixed << std::setprecision(nd) << x;
  return o.str();
}

std::string trunc_q(std::string q, size_t max_len) {
  if (q.size() <= max_len) return q;
  if (max_len <= 3) return q.substr(0, max_len);
  return q.substr(0, max_len - 3) + "...";
}

/** Keep newlines for Ollama; normalize CRLF / lone CR; tabs → space. */
std::string normalize_llm_reply(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '\r') {
      if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
      out += '\n';
    } else if (c == '\t')
      out += ' ';
    else
      out += c;
  }
  return out;
}

bool is_buy_act(std::string_view act) { return act == "BUY"; }

bool is_skip_act(std::string_view act) {
  return act.size() >= 4 && act.compare(0, 4, "SKIP") == 0;
}

ftxui::Color semantic_act_color(std::string_view act) {
  using namespace ftxui;
  if (is_buy_act(act)) return Color::RGB(120, 226, 168);
  if (is_skip_act(act)) return Color::Red;
  return Color::RGB(200, 200, 210);
}

/** Purple accent for market id + question above each LLM reply (matches mid column). */
constexpr uint8_t k_llm_market_purple_r = 125;
constexpr uint8_t k_llm_market_purple_g = 95;
constexpr uint8_t k_llm_market_purple_b = 255;

/** One log row: market id + question, then multi-line LLM with [ACT] prefix. */
ftxui::Element llm_log_block(std::string_view act, const std::string& market_id,
                             const std::string& question, const std::string& llm) {
  using namespace ftxui;
  const Color c = semantic_act_color(act);
  const Color market_c =
      Color::RGB(k_llm_market_purple_r, k_llm_market_purple_g, k_llm_market_purple_b);
  const std::string prefix = std::string("[") + std::string(act) + "] ";
  const std::string cont_indent(prefix.size(), ' ');
  std::vector<Element> top;
  if (!market_id.empty()) {
    top.push_back(text(std::string("mkt ") + market_id) | color(market_c));
  }
  {
    const std::string qdisp = question.empty() ? std::string("—") : question;
    top.push_back(paragraph(qdisp) | color(market_c));
  }

  std::vector<Element> blocks;
  if (llm.empty()) {
    blocks.push_back(text(prefix + "—") | color(c));
  } else {
    std::istringstream iss(llm);
    std::string line;
    bool first = true;
    while (std::getline(iss, line)) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      const std::string row = first ? (prefix + line) : (cont_indent + line);
      blocks.push_back(paragraph(row) | color(c) | flex);
      first = false;
    }
    if (blocks.empty()) blocks.push_back(text(prefix + "—") | color(c));
  }
  top.push_back(vbox(std::move(blocks)));
  return vbox(std::move(top));
}

std::string sparkline(const std::vector<double>& vals, size_t max_w) {
  // UTF-8 for U+2581..U+2588 (one UTF-8 char each; do not index a byte string).
  static const char* const k_blocks[8] = {
      "\xE2\x96\x81", "\xE2\x96\x82", "\xE2\x96\x83", "\xE2\x96\x84",
      "\xE2\x96\x85", "\xE2\x96\x86", "\xE2\x96\x87", "\xE2\x96\x88"};
  static const char k_full[] = "\xE2\x96\x88";
  if (vals.empty()) return "\xe2\x80\x94";  // U+2014 em dash
  size_t n = vals.size();
  if (n > max_w) n = max_w;
  auto start = vals.size() - n;
  double lo = vals[start];
  double hi = vals[start];
  for (size_t i = 0; i < n; ++i) {
    double v = vals[start + i];
    lo = std::min(lo, v);
    hi = std::max(hi, v);
  }
  std::string out;
  out.reserve(n * 4);
  if (hi <= lo) {
    for (size_t i = 0; i < n; ++i) out += k_full;
    return out;
  }
  for (size_t i = 0; i < n; ++i) {
    double v = vals[start + i];
    double t = (v - lo) / (hi - lo);
    int idx = static_cast<int>(t * 7.0);
    if (idx > 7) idx = 7;
    out += k_blocks[idx];
  }
  return out;
}

std::string bar_meter(double ratio, int w) {
  ratio = std::max(0.0, std::min(1.0, ratio));
  int filled = static_cast<int>(std::round(ratio * static_cast<double>(w)));
  // UTF-8 for U+2588 FULL BLOCK / U+2591 LIGHT SHADE (not single char).
  static const char k_full[] = "\xE2\x96\x88";
  static const char k_empty[] = "\xE2\x96\x91";
  std::string s;
  s.reserve(static_cast<size_t>(w) * 3);
  for (int i = 0; i < filled; ++i) s += k_full;
  for (int i = 0; i < w - filled; ++i) s += k_empty;
  return s;
}

ftxui::Color rgb(int r, int g, int b) {
  return ftxui::Color::RGB(static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                           static_cast<uint8_t>(b));
}

/** Minimum widths so hbox flex does not crush headers (Px→Ps, EV→bankroll, etc.). */
ftxui::Element tbl_cell(const std::string& s, int min_w) {
  using namespace ftxui;
  return text(s) | size(WIDTH, GREATER_THAN, min_w);
}

}  // namespace

void tui_push_log(TuiShared* tui, const MarketSnapshot& market, double price,
                  double p, bool cache_hit, bool filter_passed,
                  const Decision& decision, double bankroll, double loss_today,
                  double ttl_sec, std::string_view llm_reply,
                  std::string_view skip_reason) {
  if (!tui) return;
  const char* act = "SKIP";
  if (decision.action == Decision::Action::BUY) act = "BUY";
  else if (decision.action == Decision::Action::HOLD) act = "HOLD";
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
    if (s >= 3600) {
      row.ttl = std::to_string(s / 3600) + "h" + std::to_string((s % 3600) / 60) +
                "m";
    } else if (s >= 60) {
      row.ttl = std::to_string(s / 60) + "m" + std::to_string(s % 60) + "s";
    } else {
      row.ttl = std::to_string(s) + "s";
    }
  }
  row.roll = fmt_double(bankroll, 1);
  row.q = market.question;
  {
    std::string s = normalize_llm_reply(llm_reply);
    if (!skip_reason.empty()) {
      s = std::string("[") + std::string(skip_reason) + "]\n" + s;
    }
    if (s.empty()) s = "—";
    constexpr size_t kMaxLlmChars = 256 * 1024;
    if (s.size() > kMaxLlmChars) s.resize(kMaxLlmChars);
    row.llm = std::move(s);
  }
  std::lock_guard<std::mutex> lock(tui->mu);
  tui->recent.push_back(std::move(row));
  while (tui->recent.size() > TuiShared::kMaxRecent) {
    tui->recent.erase(tui->recent.begin());
  }
  tui->bankroll_hist.push_back(bankroll);
  while (tui->bankroll_hist.size() > TuiShared::kMaxHist) {
    tui->bankroll_hist.erase(tui->bankroll_hist.begin());
  }
  tui->ev_hist.push_back(decision.ev);
  while (tui->ev_hist.size() > TuiShared::kMaxHist) {
    tui->ev_hist.erase(tui->ev_hist.begin());
  }
  (void)cache_hit;
  (void)filter_passed;
  (void)loss_today;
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
  std::lock_guard<std::mutex> lock(tui->mu);
  ++tui->poll_seq;
  tui->last_poll_at = std::time(nullptr);
  tui->last_market_count = market_count;
}

void tui_set_scan_summary(TuiShared* tui, std::string line) {
  if (!tui) return;
  std::lock_guard<std::mutex> lock(tui->mu);
  tui->scan_summary_line = std::move(line);
}

void tui_on_sigint() {
  if (g_active_screen) g_active_screen->Exit();
}

void run_tui(TuiShared& state, std::atomic<bool>& g_run) {
  using namespace ftxui;
  auto screen = ScreenInteractive::Fullscreen();
  g_active_screen = &screen;
  screen.TrackMouse(true);

  Box box_signals;
  Box box_llm;

  std::thread tick([&] {
    // Let ScreenInteractive::Loop() run PreMain/Install so PostEvent isn't dropped.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    while (g_run.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      screen.PostEvent(Event::Custom);
      screen.RequestAnimationFrame();
    }
  });

  auto cmp = Renderer([&] {
    std::vector<TuiUiRow> rows;
    std::vector<double> bh;
    std::vector<double> eh;
    std::string poll_err;
    bool poll_ok = true;
    std::string log_path;
    std::string outcome_stats_path;
    std::string outcome_pending_path;
    int poll_sec = 60;
    std::string llm_banner;
    uint64_t poll_seq = 0;
    std::time_t last_poll_at = 0;
    size_t last_market_count = 0;
    bool follow_tail = true;
    int scroll_top = 0;
    std::string scan_summary_line;
    {
      std::lock_guard<std::mutex> lock(state.mu);
      rows = state.recent;
      bh = state.bankroll_hist;
      eh = state.ev_hist;
      poll_err = state.poll_error;
      poll_ok = state.poll_ok;
      log_path = state.log_path;
      outcome_stats_path = state.outcome_stats_path;
      outcome_pending_path = state.outcome_pending_path;
      poll_sec = state.poll_sec;
      llm_banner = state.llm_banner;
      poll_seq = state.poll_seq;
      last_poll_at = state.last_poll_at;
      last_market_count = state.last_market_count;
      follow_tail = state.mid_follow_tail;
      scroll_top = state.mid_scroll_top;
      scan_summary_line = state.scan_summary_line;
    }

    int oc_wins = 0;
    int oc_resolved = 0;
    int oc_roll_wins = 0;
    int oc_roll_n = 0;
    int oc_pending = 0;
    if (!outcome_stats_path.empty() || !outcome_pending_path.empty()) {
      if (!outcome_stats_path.empty()) {
        std::ifstream st(outcome_stats_path);
        if (st) {
          try {
            nlohmann::json j;
            st >> j;
            if (j.is_object()) {
              oc_wins = j.value("wins", 0);
              oc_resolved = j.value("resolved", 0);
              if (j.contains("recent_win_flags") &&
                  j["recent_win_flags"].is_array()) {
                for (const auto& v : j["recent_win_flags"]) {
                  if (!v.is_number()) continue;
                  ++oc_roll_n;
                  if (v.get<int>() != 0) ++oc_roll_wins;
                }
              }
            }
          } catch (...) {
          }
        }
      }
      if (!outcome_pending_path.empty()) {
        std::ifstream pt(outcome_pending_path);
        if (pt) {
          try {
            nlohmann::json j;
            pt >> j;
            if (j.is_array()) {
              oc_pending = static_cast<int>(j.size());
            }
          } catch (...) {
          }
        }
      }
    }

    int buys = 0, holds = 0, skips = 0;
    for (const auto& r : rows) {
      if (r.act == "BUY") {
        ++buys;
      } else if (r.act == "HOLD") {
        ++holds;
      } else {
        ++skips;
      }
    }
    const int n_stats = buys + holds + skips;
    const double buy_r =
        n_stats > 0 ? static_cast<double>(buys) / static_cast<double>(n_stats)
                    : 0.0;

    double last_br = 10000.0;
    double last_ev = 0.0;
    if (!rows.empty()) {
      last_br = std::strtod(rows.back().roll.c_str(), nullptr);
      last_ev = std::strtod(rows.back().ev.c_str(), nullptr);
    }

    const int n = static_cast<int>(rows.size());

    // Fixed half-heights: flex+yflex was dominated by LLM content min_y (huge),
    // so the signals pane collapsed. Split the middle column explicitly.
    const int term_h = screen.dimy();
    const int top_bar_lines = 5;
    const int footer_lines = 1;
    const int avail_mid =
        std::max(6, term_h - top_bar_lines - footer_lines);
    const int pane_h0 = avail_mid / 2;
    const int pane_h1 = avail_mid - pane_h0;
    const int max_visible =
        std::max(2, std::min(pane_h0, pane_h1) - 2);
    const int max_start = std::max(0, n - max_visible);
    int st = scroll_top;
    if (follow_tail)
      st = max_start;
    else
      st = std::max(0, std::min(st, max_start));
    {
      std::lock_guard<std::mutex> lock(state.mu);
      state.mid_scroll_top = st;
      state.mid_last_max_visible = max_visible;
    }
    const size_t start = static_cast<size_t>(st);
    const size_t end = std::min(rows.size(), start + static_cast<size_t>(max_visible));

    const bool llm_off =
        llm_banner.size() >= 8 &&
        llm_banner.compare(0, 8, "LLM: OFF") == 0;
    Element llm_line =
        llm_banner.empty()
            ? text("")
            : (llm_off ? text(llm_banner) | color(Color::Red)
                       : text(llm_banner) | color(rgb(120, 226, 168)));

    Element outcome_win_line = text("");
    Element outcome_queue_line = text("");
    if (!outcome_stats_path.empty() || !outcome_pending_path.empty()) {
      const double pct_all =
          oc_resolved > 0 ? (100.0 * static_cast<double>(oc_wins) /
                             static_cast<double>(oc_resolved))
                          : 0.0;
      const double pct_roll =
          oc_roll_n > 0 ? (100.0 * static_cast<double>(oc_roll_wins) /
                           static_cast<double>(oc_roll_n))
                        : pct_all;
      std::string win_txt;
      if (oc_roll_n > 0) {
        win_txt = "BUY outcomes  rolling " + fmt_double(pct_roll, 1) + "% (" +
                  std::to_string(oc_roll_wins) + "/" + std::to_string(oc_roll_n) +
                  ")";
        if (oc_resolved > 0) {
          win_txt += "  ·  all-time " + fmt_double(pct_all, 1) + "% (" +
                     std::to_string(oc_wins) + "/" + std::to_string(oc_resolved) +
                     ")";
        }
      } else if (oc_resolved > 0) {
        win_txt = "BUY outcomes  " + fmt_double(pct_all, 1) + "%  (" +
                  std::to_string(oc_wins) + "W / " + std::to_string(oc_resolved) +
                  " resolved)";
      }
      if (!win_txt.empty()) {
        outcome_win_line = text(win_txt) | color(rgb(180, 200, 255));
      }
      if (!outcome_pending_path.empty()) {
        outcome_queue_line =
            text("Resolution queue  " + std::to_string(oc_pending)) | dim;
      }
    }

    std::string poll_line =
        "poll #" + std::to_string(poll_seq) + "  " +
        (last_poll_at ? fmt_ts(last_poll_at) : std::string("--")) + "  " +
        std::to_string(last_market_count) + " mkts";
    Element scan_line_el = text("");
    if (!scan_summary_line.empty()) {
      scan_line_el =
          text(scan_summary_line) | color(rgb(180, 220, 200));
    }
    Element stats = vbox({
        llm_line,
        text(poll_line) | color(rgb(180, 180, 200)),
        scan_line_el,
        text("rows (view)   " + std::to_string(n) +
             (n > 0 ? "  [" + std::to_string(st + 1) + "–" +
                          std::to_string(static_cast<int>(end)) + "]"
                    : "")) |
            color(rgb(63, 220, 238)),
        text("BUY/HOLD/SKIP  " + std::to_string(buys) + "/" +
             std::to_string(holds) + "/" + std::to_string(skips)),
        text("BUY share      " + bar_meter(buy_r, 14) + "  " +
             fmt_double(100.0 * buy_r, 1) + "%") |
            color(rgb(120, 226, 168)),
        text("bankroll       " + fmt_double(last_br, 2)) | color(rgb(120, 226, 168)),
        text("last EV        " + fmt_double(last_ev, 4)) | color(rgb(249, 214, 92)),
        outcome_win_line,
        outcome_queue_line,
        separator(),
        text("poll " + std::to_string(poll_sec) +
             "s between full scans (.env POLL_INTERVAL_SEC)") |
            dim,
        text("rows grow while a scan runs; long idle = waiting next poll") |
            dim,
        text("log " + log_path) | dim,
    });

    if (!poll_ok && !poll_err.empty()) {
      stats = vbox({
          stats,
          text("fetch: " + poll_err) | color(Color::Red),
      });
    }

    std::vector<Element> table_rows;
    table_rows.push_back(
        hbox({tbl_cell("Time", 17) | bold, tbl_cell("Act", 10) | bold,
              tbl_cell("Px", 7) | bold, tbl_cell("p", 7) | bold,
              tbl_cell("EV", 8) | bold, tbl_cell("TTL", 10) | bold,
              tbl_cell("Roll", 10) | bold, text("Question") | flex | bold}));
    for (size_t i = start; i < end; ++i) {
      const auto& r = rows[i];
      Element row_el = hbox({
          tbl_cell(r.t, 17),
          tbl_cell(r.act, 10),
          tbl_cell(r.price, 7),
          tbl_cell(r.p, 7),
          tbl_cell(r.ev, 8),
          tbl_cell(r.ttl, 10),
          tbl_cell(r.roll, 10),
          text(trunc_q(r.q, 64)) | flex,
      });
      row_el = row_el | color(semantic_act_color(r.act));
      table_rows.push_back(std::move(row_el));
    }
    Element table_body = vbox(std::move(table_rows));

    std::vector<Element> llm_rows_el;
    if (rows.empty()) {
      llm_rows_el.push_back(text("(no signals yet)") | dim);
    } else {
      for (size_t i = start; i < end; ++i) {
        const auto& r = rows[i];
        llm_rows_el.push_back(
            llm_log_block(r.act, r.market_id, r.q, r.llm));
      }
    }
    Element llm_body = vbox(std::move(llm_rows_el));

    Element sparks = vbox({
        text("Bankroll (tail)") | bold | color(rgb(63, 220, 238)),
        text(sparkline(bh, 56)) | color(rgb(120, 226, 168)),
        separator(),
        text("EV (tail)") | bold | color(rgb(63, 220, 238)),
        text(sparkline(eh, 56)) | color(rgb(249, 214, 92)),
        filler(),
    });

    Element left =
        window(text(" Status ") | bold | color(rgb(38, 201, 255)), stats) |
        size(WIDTH, GREATER_THAN, 44);
    Element mid = vbox({
        window(text(" Recent signals ") | bold | color(rgb(125, 95, 255)),
               yframe(table_body) | reflect(box_signals)) |
            size(HEIGHT, EQUAL, pane_h0) | flex,
        window(text(" LLM (Ollama) ") | bold | color(rgb(125, 95, 255)),
               yframe(llm_body) | reflect(box_llm)) |
            size(HEIGHT, EQUAL, pane_h1) | flex,
    }) | flex;
    Element right =
        window(text(" Sparklines ") | bold | color(rgb(38, 201, 255)), sparks) |
        size(WIDTH, GREATER_THAN, 36);

    Element top_bar =
        vbox({
            hbox({text(" ● TradingBot ") | bold | color(rgb(38, 201, 255)),
                  text(" terminal monitor ") | dim,
                  filler(),
                  text(" clock ") | dim,
                  text(fmt_now_local()) | color(rgb(139, 213, 255)),
                  text("  q quit ") | dim}) |
                bgcolor(rgb(13, 17, 24)),
            text(std::string(80, '=')) | dim | color(rgb(26, 106, 138)),
            hbox({text(" log ") | dim, text(log_path) | color(rgb(139, 213, 255)),
                  filler(),
                  text(" poll ") | dim, text(std::to_string(poll_sec) + "s") | dim}),
        }) |
        bgcolor(rgb(10, 13, 18));

    return vbox({
               top_bar,
               hbox({left, mid | flex, right}) | flex,
               hbox({filler(),
                     text(" scroll: PgUp/PgDn or wheel (trackpad may need iTerm2) · "
                          "q quit ") |
                         dim,
                     filler()}) |
                   bgcolor(rgb(13, 17, 24)),
           }) |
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
      int st = state.mid_scroll_top + delta;
      st = std::max(0, std::min(st, mx));
      state.mid_scroll_top = st;
      state.mid_follow_tail = (st >= mx);
    };
    if (e.is_mouse()) {
      const auto& m = e.mouse();
      if (m.button != Mouse::WheelUp && m.button != Mouse::WheelDown)
        return false;
      // reflect() boxes can disagree with terminal coords; also accept wheel in
      // the middle column (between Status ~44 cols and Sparklines ~36 cols).
      const int dimy = screen.dimy();
      const int dimx = screen.dimx();
      constexpr int kLeftPanelMin = 44;
      constexpr int kRightPanelMin = 36;
      const int mid_left = kLeftPanelMin;
      const int mid_right = dimx > kLeftPanelMin + kRightPanelMin + 4
                                ? dimx - kRightPanelMin
                                : dimx;
      const bool in_mid_column = m.x >= mid_left && m.x < mid_right && m.y >= 2 &&
                                 m.y < dimy - 1;
      const bool in_pane = box_signals.Contain(m.x, m.y) ||
                           box_llm.Contain(m.x, m.y) || in_mid_column;
      if (!in_pane) return false;
      const int step = 3;
      apply_scroll(m.button == Mouse::WheelUp ? -step : step);
      return true;
    }
    if (e == Event::PageUp) {
      int page = 1;
      {
        std::lock_guard<std::mutex> lock(state.mu);
        page = std::max(1, state.mid_last_max_visible);
      }
      apply_scroll(-page);
      return true;
    }
    if (e == Event::PageDown) {
      int page = 1;
      {
        std::lock_guard<std::mutex> lock(state.mu);
        page = std::max(1, state.mid_last_max_visible);
      }
      apply_scroll(page);
      return true;
    }
    if (e == Event::ArrowUp) {
      apply_scroll(-1);
      return true;
    }
    if (e == Event::ArrowDown) {
      apply_scroll(1);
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

  screen.Loop(cmp);
  g_run = false;
  g_active_screen = nullptr;
  tick.join();
}
