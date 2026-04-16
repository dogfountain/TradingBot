#!/usr/bin/env python3
"""
Offline analytics for Polymarket AI Bot CSV logs (pandas).

Computes win-rate proxy, average EV, LLM cache hit-rate, and filter pass rate.
(Max drawdown is omitted unless a legacy ``bankroll`` column exists.)

Usage:

  python scripts/analytics.py                         # ./bot_signals.csv
  python scripts/analytics.py bot_signals.csv --window 2000
  python scripts/analytics.py bot_signals.csv --json  # machine-readable
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import pandas as pd


def _summary(df: pd.DataFrame) -> dict[str, float | int]:
    cache_hit = df["cache_hit"].astype(bool) if "cache_hit" in df.columns else None
    filter_passed = (
        df["filter_passed"].astype(bool)
        if "filter_passed" in df.columns
        else None
    )

    ev = df["ev"].astype(float) if "ev" in df.columns else pd.Series(dtype=float)
    bankroll = (
        df["bankroll"].astype(float)
        if "bankroll" in df.columns
        else pd.Series(dtype=float)
    )

    out: dict[str, float | int] = {
        "rows": len(df),
        "avg_ev": float(ev.mean()) if not ev.empty else float("nan"),
        "buy_rate": (
            float((df["action"] == "BUY").mean())
            if "action" in df.columns
            else float("nan")
        ),
        "llm_cache_hit_rate": (
            float(cache_hit.mean()) if cache_hit is not None else float("nan")
        ),
        "filter_pass_rate": (
            float(filter_passed.mean())
            if filter_passed is not None
            else float("nan")
        ),
    }

    if not bankroll.empty:
        peak = bankroll.cummax()
        dd = (bankroll - peak) / peak.replace(0, float("nan"))
        out["max_drawdown_frac"] = float(dd.min())

    return out


def main() -> int:
    p = argparse.ArgumentParser(description="Analyze bot_signals.csv")
    p.add_argument(
        "csv", type=Path, nargs="?", default=Path("bot_signals.csv"),
    )
    p.add_argument(
        "--window", type=int, default=500,
        help="tail rows for stats (use 0 for the whole file)",
    )
    p.add_argument(
        "--json", action="store_true",
        help="emit summary as JSON instead of a human-readable series",
    )
    args = p.parse_args()

    if args.window < 0:
        print("--window must be >= 0", file=sys.stderr)
        return 2
    if not args.csv.is_file():
        print(f"Missing {args.csv}", file=sys.stderr)
        return 1

    try:
        df = pd.read_csv(args.csv)
    except pd.errors.ParserError as e:
        print(f"Could not parse {args.csv}: {e}", file=sys.stderr)
        return 1
    except pd.errors.EmptyDataError:
        print(f"{args.csv} is empty", file=sys.stderr)
        return 1

    if args.window and len(df) > args.window:
        df = df.tail(args.window)

    if df.empty:
        if args.json:
            print(json.dumps({"rows": 0}))
        else:
            print("No rows")
        return 0

    out = _summary(df)
    if args.json:
        print(json.dumps(out, indent=2, sort_keys=True))
    else:
        print(pd.Series(out).to_string())
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
