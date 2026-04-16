#!/usr/bin/env bash
# Build a macOS .app bundle that launches Terminal and runs the bot with a TTY.
# Usage: ./scripts/make_macos_app.sh [path/to/bot_binary]
# Default binary: ./build/bot, then ./bot
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
BIN="${1:-}"
if [[ -z "$BIN" ]]; then
  if [[ -x "$ROOT/build/bot" ]]; then BIN="$ROOT/build/bot"
  elif [[ -x "$ROOT/bot" ]]; then BIN="$ROOT/bot"
  else
    echo "No bot binary found. Build first, e.g.:"
    echo "  cmake -S . -B build && cmake --build build -j"
    exit 1
  fi
fi
APP="$ROOT/TradingBot.app"
EXE="$APP/Contents/MacOS"
mkdir -p "$EXE"
cp -f "$BIN" "$EXE/TradingBot.bin"
chmod +x "$EXE/TradingBot.bin"

cat > "$EXE/TradingBot" <<'LAUNCHER'
#!/bin/bash
# cwd = directory containing TradingBot.app (project root when .app lives in repo).
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
BIN="$HERE/TradingBot.bin"
osascript <<APPLESCRIPT
tell application "Terminal"
    activate
    do script "cd \"$ROOT\" && if [[ -f .env ]]; then set -a; source .env; set +a; fi; exec \"$BIN\""
end tell
APPLESCRIPT
LAUNCHER
chmod +x "$EXE/TradingBot"

cat > "$APP/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleExecutable</key>
  <string>TradingBot</string>
  <key>CFBundleIdentifier</key>
  <string>com.polymarket.tradingbot</string>
  <key>CFBundleName</key>
  <string>TradingBot</string>
  <key>CFBundlePackageType</key>
  <string>APPL</string>
  <key>CFBundleVersion</key>
  <string>1.0</string>
  <key>CFBundleShortVersionString</key>
  <string>1.0</string>
  <key>LSMinimumSystemVersion</key>
  <string>11.0</string>
  <key>NSHighResolutionCapable</key>
  <true/>
</dict>
</plist>
PLIST

echo "Created $APP"
echo "Double-click opens Terminal in: $ROOT"
echo "Place .env in $ROOT (parent of TradingBot.app) or run from Terminal."
