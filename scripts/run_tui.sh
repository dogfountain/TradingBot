#!/usr/bin/env bash
# Run the btop-style terminal dashboard (tails LOG_CSV_PATH, default bot_signals.csv).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
if [[ -f .env ]]; then
  set -a
  # shellcheck disable=SC1091
  source .env
  set +a
fi
PY="${ROOT}/.venv-tui/bin/python"
if [[ -x "$PY" ]]; then
  exec "$PY" "${ROOT}/scripts/bot_tui.py" "$@"
fi
exec python3 "${ROOT}/scripts/bot_tui.py" "$@"
