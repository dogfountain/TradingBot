#!/usr/bin/env python3
"""
Offline analytics for Polymarket AI Bot CSV logs (pandas).
Computes win-rate proxy, average EV, LLM cache hit-rate, and filter pass rate.
(Max drawdown is omitted unless a legacy `bankroll` column exists.)
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

import pandas as pd


def main() -> int:
    p = argparse.ArgumentParser(description="Analyze bot_signals.csv")
    p.add_argument("csv", type=Path, nargs="?", default=Path("bot_signals.csv"))
    p.add_argument("--window", type=int, default=500, help="tail rows for stats")
    args = p.parse_args()
    if not args.csv.is_file():
        print(f"Missing {args.csv}", file=sys.stderr)
        return 1

    df = pd.read_csv(args.csv)
    if args.window and len(df) > args.window:
        df = df.tail(args.window)

    n = len(df)
    if n == 0:
        print("No rows")
        return 0

    cache_hit = df["cache_hit"].astype(bool) if "cache_hit" in df.columns else None
    filter_passed = (
        df["filter_passed"].astype(bool) if "filter_passed" in df.columns else None
    )

    ev = df["ev"].astype(float) if "ev" in df.columns else pd.Series(dtype=float)
    bankroll = (
        df["bankroll"].astype(float) if "bankroll" in df.columns else pd.Series(dtype=float)
    )

    out = {
        "rows": n,
        "avg_ev": float(ev.mean()) if not ev.empty else float("nan"),
        "buy_rate": float((df["action"] == "BUY").mean())
        if "action" in df.columns
        else float("nan"),
        "llm_cache_hit_rate": float(cache_hit.mean()) if cache_hit is not None else float("nan"),
        "filter_pass_rate": float(filter_passed.mean()) if filter_passed is not None else float("nan"),
    }

    if not bankroll.empty:
        peak = bankroll.cummax()
        dd = (bankroll - peak) / peak.replace(0, float("nan"))
        out["max_drawdown_frac"] = float(dd.min())

    print(pd.Series(out).to_string())
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
