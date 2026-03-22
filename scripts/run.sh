#!/usr/bin/env bash
# Load .env from repo root (if present) and run the bot binary.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
if [[ -f .env ]]; then
  set -a
  # shellcheck disable=SC1091
  source .env
  set +a
fi
exec "${BOT_BINARY:-$ROOT/bot}" "$@"
