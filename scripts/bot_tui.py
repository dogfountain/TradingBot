#!/usr/bin/env python3
"""
Terminal dashboard for Polymarket AI Bot — btop-inspired layout.
Tails ``--log`` (default $LOG_CSV_PATH or bot_signals.csv) written by ./bot.

  pip install -r requirements-tui.txt
  python scripts/bot_tui.py --log bot_signals.csv --pending buy_outcomes_pending.json

Env: LOG_CSV_PATH, BUY_OUTCOME_PENDING_PATH, POLL_INTERVAL_SEC (display only).
CLI flags win over env vars.
"""

from __future__ import annotations

import argparse
import csv
import io
import json
import os
import sys
from collections import Counter
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path

from textual.app import App, ComposeResult
from textual.binding import Binding
from textual.containers import Horizontal, ScrollableContainer, Vertical
from textual.widgets import DataTable, Footer, Static


def _env_path(key: str, default: str) -> Path:
    v = os.environ.get(key, default).strip()
    return Path(v).expanduser()


def tail_csv_rows(
    path: Path, max_rows: int = 250, tail_bytes: int = 786_432
) -> tuple[list[dict[str, str]], str | None]:
    """Return the last ``max_rows`` data rows as dicts; error string otherwise.

    Reads the file in 4 KiB chunks from a ``tail_bytes`` offset at EOF and
    stitches whole lines out of a reassembly buffer. A partial first line
    (we seeked mid-row) is discarded; a partial last line (writer is mid-
    append) is held over so we never hand the CSV parser a split row.
    Header rows and blank lines are skipped; a missing header (because the
    seek offset landed past the first newline) is tolerated.
    """
    if not path.exists():
        return [], f"missing: {path}"
    try:
        with open(path, "rb") as f:
            f.seek(0, 2)
            size = f.tell()
            start = max(0, size - tail_bytes)
            f.seek(start)
            # Drain in small chunks; a single giant read is fine too but the
            # chunked form makes the partial-line handling explicit.
            buf = bytearray()
            while True:
                chunk = f.read(4096)
                if not chunk:
                    break
                buf.extend(chunk)
            # Discard potential partial first line if we seeked past the
            # beginning of the file (mid-row) so we don't try to parse half
            # a field.
            if start > 0:
                nl = buf.find(b"\n")
                if nl >= 0:
                    buf = buf[nl + 1 :]
            # Keep any partial trailing line in a buffer for the *next* call
            # (stateless here — we just drop it since we're not streaming).
            last_nl = buf.rfind(b"\n")
            if last_nl >= 0:
                complete = buf[: last_nl + 1]
            else:
                complete = b""
            text = complete.decode("utf-8", errors="replace")
    except OSError as e:
        return [], str(e)

    lines = [ln for ln in text.splitlines() if ln.strip()]
    if not lines:
        return [], "empty file"
    # Chunk may start after the real header line; if the first line looks
    # like data (no "timestamp" token), drop it — DictReader would treat it
    # as a malformed header.
    if "timestamp" not in lines[0].lower():
        lines = lines[1:]
    if not lines:
        return [], "no complete rows"

    reader = csv.DictReader(io.StringIO("\n".join(lines)))
    try:
        rows = list(reader)
    except csv.Error as e:
        return [], f"csv: {e}"
    if not rows:
        return [], "no rows"
    return rows[-max_rows:], None


def sparkline(values: list[float], width: int = 48) -> str:
    """Unicode block sparkline (btop-style micro chart)."""
    if not values:
        return "—"
    vals = values[-width:]
    lo, hi = min(vals), max(vals)
    blocks = "▁▂▃▄▅▆▇█"
    if hi <= lo:
        return "█" * len(vals)
    out = []
    for v in vals:
        t = (v - lo) / (hi - lo)
        idx = min(int(t * 7), 7)
        out.append(blocks[idx])
    return "".join(out)


def fmt_float(s: str, nd: int = 4) -> str:
    try:
        return f"{float(s):.{nd}f}"
    except (TypeError, ValueError):
        return s[:12]


def file_mtime_str(path: Path) -> str:
    try:
        return datetime.fromtimestamp(path.stat().st_mtime).strftime("%H:%M:%S")
    except OSError:
        return "—"


def bar_meter(ratio: float, width: int = 14) -> str:
    """Filled block bar (btop-style)."""
    ratio = max(0.0, min(1.0, ratio))
    filled = int(round(ratio * width))
    return "█" * filled + "░" * (width - filled)


def fmt_ts(s: str) -> str:
    try:
        x = float(s)
        if x > 1e12:
            x /= 1000.0
        from datetime import timezone

        dt = datetime.fromtimestamp(x, tz=timezone.utc)
        return dt.strftime("%m-%d %H:%M:%S")
    except (TypeError, ValueError, OSError):
        return s[:19] if len(s) > 19 else s


@dataclass
class Summary:
    rows: int
    buys: int
    skips: int
    cache_hits: int
    filter_pass: int
    last_loss: str
    last_ev: str


def summarize(rows: list[dict[str, str]]) -> Summary:
    act = Counter((r.get("action") or "?").upper() for r in rows)
    skip_like = sum(
        1
        for r in rows
        if (r.get("action") or "").upper().startswith("SKIP")
    )
    ch = sum(1 for r in rows if r.get("cache_hit") == "1")
    fp = sum(1 for r in rows if r.get("filter_passed") == "1")
    last = rows[-1] if rows else {}
    return Summary(
        rows=len(rows),
        buys=act.get("BUY", 0),
        skips=skip_like,
        cache_hits=ch,
        filter_pass=fp,
        last_loss=last.get("loss_today", "—"),
        last_ev=last.get("ev", "—"),
    )


class BotTui(App):
    """btop-inspired TradingBot monitor."""

    BINDINGS = [
        Binding("q", "quit", "Quit"),
        Binding("r", "refresh", "Refresh"),
    ]

    CSS = """
    Screen {
        background: #0f1115;
    }
    #title-bar {
        dock: top;
        height: 4;
        background: #0a0d12;
        border-bottom: heavy #26c9ff;
        padding: 0 0;
        margin-bottom: 0;
    }
    #title-inner {
        height: 1;
        padding: 0 1;
        background: #0d1118;
    }
    #title-strip {
        height: 1;
        color: #1a6a8a;
        background: #0a1620;
        padding: 0 1;
    }
    #subtitle {
        height: 1;
        color: #7a8a9e;
        background: #0d1118;
        padding: 0 1;
    }
    #main-row {
        height: 1fr;
        min-height: 12;
    }
    .panel {
        border: tall #2ec27e;
        background: #12161d;
        padding: 0 1;
    }
    .panel-title {
        color: #3fdcee;
        text-style: bold;
        height: 1;
        margin-bottom: 1;
    }
    #stats-col {
        width: 28;
        min-width: 24;
    }
    #spark-col {
        width: 36;
        min-width: 28;
    }
    #spark-ev {
        color: #f9d65c;
    }
    #table-wrap {
        min-width: 40;
    }
    #table-scroll {
        height: 1fr;
        min-height: 8;
        border: none;
    }
    DataTable {
        background: #0c0f14;
        border: tall #7d5fff;
    }
    DataTable > .datatable--header {
        background: #1a2230;
        color: #8bd5ff;
        text-style: bold;
    }
    Footer {
        background: #0d1118;
        color: #6b7a8f;
    }
    """

    def __init__(self, csv_path: Path, pending_path: Path, tail_bytes: int,
                 **kwargs) -> None:
        super().__init__(**kwargs)
        self._csv_path = csv_path
        self._pending_path = pending_path
        self._tail_bytes = tail_bytes

    def compose(self) -> ComposeResult:
        csv_path = self._csv_path
        poll_hint = os.environ.get("POLL_INTERVAL_SEC", "60")
        title_rich = (
            "[bold #26c9ff]●[/] [bold #e6edf3]TradingBot[/] "
            "[dim #5c6d82]terminal monitor[/]  "
            f"[dim]poll≈{poll_hint}s[/]"
        )
        strip = "▓" * 120
        with Vertical(id="title-bar"):
            yield Static(title_rich, id="title-inner")
            yield Static(strip, id="title-strip")
            yield Static(
                f"[dim]log[/] [bold #8bd5ff]{csv_path}[/]   "
                f"[dim]mtime[/] —   "
                "[dim]r[/] refresh   [dim]q[/] quit ",
                id="subtitle",
            )
        with Horizontal(id="main-row"):
            with Vertical(id="stats-col", classes="panel"):
                yield Static("◆ Status", classes="panel-title")
                yield Static("", id="stats-body")
            with Vertical(id="table-wrap", classes="panel"):
                yield Static("◆ Recent signals (tail)", classes="panel-title")
                with ScrollableContainer(id="table-scroll"):
                    yield DataTable(zebra_stripes=True, cursor_type="row", id="sig-table")
            with Vertical(id="spark-col", classes="panel"):
                yield Static("◆ EV (tail)", classes="panel-title")
                yield Static("", id="spark-ev")
        yield Footer()

    def on_mount(self) -> None:
        table = self.query_one("#sig-table", DataTable)
        table.add_columns(
            "Time",
            "Act",
            "Price",
            "p",
            "EV",
            "TTL",
            "Question",
        )
        self.set_interval(0.4, self._refresh)
        self._refresh()

    def action_refresh(self) -> None:
        self._refresh()

    def _refresh(self) -> None:
        rows, err = tail_csv_rows(self._csv_path, tail_bytes=self._tail_bytes)
        self._apply_data(rows, err)

    def _apply_data(self, rows: list[dict[str, str]], err: str | None) -> None:
        stats = self.query_one("#stats-body", Static)
        if err:
            stats.update(
                f"[#ff5f5f]CSV[/] {err}\n\n"
                "Run the bot with ./scripts/run.sh\n"
                "so it writes the log file."
            )
            self.query_one("#spark-ev", Static).update("—")
            self.query_one("#subtitle", Static).update(
                f"[dim]log[/] [bold #8bd5ff]{self._csv_path}[/]   "
                f"[dim]mtime[/] [bold #ff5f5f]—[/]   "
                "[dim]r[/] refresh   [dim]q[/] quit ",
            )
            t = self.query_one("#sig-table", DataTable)
            t.clear(columns=True)
            t.add_columns(
                "Time", "Act", "Price", "p", "EV", "TTL", "Question"
            )
            return

        s = summarize(rows)
        pending_ids: set[str] = set()
        pp = self._pending_path
        if pp.is_file():
            try:
                arr = json.loads(pp.read_text(encoding="utf-8"))
                if isinstance(arr, list):
                    for o in arr:
                        if isinstance(o, dict):
                            mid = o.get("market_id")
                            if mid:
                                pending_ids.add(str(mid))
            except (OSError, json.JSONDecodeError, TypeError, ValueError):
                pass
        buy_in_prog = sum(
            1
            for r in rows
            if (r.get("action") or "").upper() == "BUY"
            and (r.get("market_id") or "") in pending_ids
        )
        cache_r = (s.cache_hits / s.rows) if s.rows else 0.0
        bip_note = (
            f"  ([bold #7a8a9e]{buy_in_prog}[/] BUY in-progress)"
            if buy_in_prog
            else ""
        )
        stats.update(
            f"rows (window) [bold #3fdcee]{s.rows}[/]\n"
            f"BUY/SKIP       [bold #78e2a8]{s.buys}[/]/"
            f"[bold #7a8a9e]{s.skips}[/]{bip_note}\n"
            f"cache hit      [bold #26c9ff]{bar_meter(cache_r)}[/] "
            f"[dim]{s.cache_hits}[/]\n"
            f"filter pass    [bold #7d5fff]{s.filter_pass}[/]\n"
            f"loss today     [bold #ff8b8b]{fmt_float(s.last_loss, 2)}[/]\n"
            f"last EV        [bold #f9d65c]{fmt_float(s.last_ev, 4)}[/]\n"
            f"log mtime      [dim #8bd5ff]{file_mtime_str(self._csv_path)}[/]"
        )
        sub = self.query_one("#subtitle", Static)
        sub.update(
            f"[dim]log[/] [bold #8bd5ff]{self._csv_path}[/]   "
            f"[dim]mtime[/] [bold #26c9ff]{file_mtime_str(self._csv_path)}[/]   "
            "[dim]r[/] refresh   [dim]q[/] quit ",
        )

        evs: list[float] = []
        for r in rows:
            try:
                evs.append(float(r.get("ev", "nan")))
            except ValueError:
                pass
        evs = [x for x in evs if x == x]
        self.query_one("#spark-ev", Static).update(sparkline(evs))

        t = self.query_one("#sig-table", DataTable)
        t.clear()
        show = rows[-120:] if len(rows) > 120 else rows
        for r in show:
            q = r.get("question") or ""
            if len(q) > 42:
                q = q[:39] + "..."
            ttl_raw = (r.get("ttl_sec") or "").strip()
            if not ttl_raw:
                ttl_cell = "—"
            else:
                try:
                    sec = int(float(ttl_raw))
                    if sec < 0:
                        ttl_cell = "—"
                    elif sec >= 3600:
                        ttl_cell = f"{sec // 3600}h{(sec % 3600) // 60}m"
                    elif sec >= 60:
                        ttl_cell = f"{sec // 60}m{sec % 60}s"
                    else:
                        ttl_cell = f"{sec}s"
                except ValueError:
                    ttl_cell = ttl_raw[:10]
            t.add_row(
                fmt_ts(r.get("timestamp", "")),
                r.get("action", ""),
                fmt_float(r.get("price", "0"), 3),
                fmt_float(r.get("p", "0"), 3),
                fmt_float(r.get("ev", "0"), 4),
                ttl_cell,
                q,
            )


def _parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(
        description="btop-style terminal monitor for the TradingBot CSV log.",
    )
    p.add_argument(
        "--log",
        default=os.environ.get("LOG_CSV_PATH", "bot_signals.csv"),
        help="Path to bot_signals.csv (default: $LOG_CSV_PATH or bot_signals.csv)",
    )
    p.add_argument(
        "--pending",
        default=os.environ.get(
            "BUY_OUTCOME_PENDING_PATH", "buy_outcomes_pending.json"
        ),
        help="Path to buy_outcomes_pending.json",
    )
    p.add_argument(
        "--tail-bytes",
        type=int,
        default=int(os.environ.get("BOT_TUI_TAIL_BYTES", "786432")),
        help="Bytes of tail to read on each refresh (default 768 KiB)",
    )
    return p.parse_args(argv)


def main() -> None:
    args = _parse_args()
    if args.tail_bytes <= 0:
        print("--tail-bytes must be > 0", file=sys.stderr)
        sys.exit(2)
    BotTui(
        csv_path=Path(args.log).expanduser(),
        pending_path=Path(args.pending).expanduser(),
        tail_bytes=args.tail_bytes,
    ).run()


if __name__ == "__main__":
    main()
