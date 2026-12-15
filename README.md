# TradingBot

[![CI](https://github.com/dogfountain/TradingBot/actions/workflows/ci.yml/badge.svg)](https://github.com/dogfountain/TradingBot/actions/workflows/ci.yml)

A Polymarket AI bot. C++ trading daemon matching **Architecture v2**: market scan → **pre-LLM filter** → **probability cache** → LLM (optional) → Kelly/EV **strategy** (hot `decide()`, no virtuals) → **risk** → **execution** (paper by default). HTTP uses **libcurl** with a small RAII wrapper. JSON via vendored [nlohmann/json](https://github.com/nlohmann/json).

## Build

**CMake** (recommended):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/bot
```

**Make** (no CMake):

```bash
make
./bot
```

Requires **libcurl**, **OpenSSL** (for Polymarket Builder HMAC signing), and a C++17 compiler. On macOS: `brew install openssl@3` if the linker cannot find `-lcrypto`. The `Makefile` picks up Homebrew OpenSSL automatically when present.

## Secrets and `.env`

The binary only reads **environment variables** (`std::getenv`). it does **not** parse `.env` by itself.

1. Copy the template: `cp .env.example .env` (`.env` is gitignored).
2. If `USE_LLM=1`, set **`LOCAL_LLM=1`** and run a local OpenAI-compatible server (Ollama default. see below).
3. **`POLYMARKET_API_KEY`** is usually empty for the public Gamma markets URL. set it only if your HTTP gateway requires a bearer token.
4. Optional: **`POLY_BUILDER_API_KEY`**, **`POLY_BUILDER_SECRET`**, **`POLY_BUILDER_PASSPHRASE`** from [Polymarket Builder keys](https://docs.polymarket.com/builders/api-keys) , enables HMAC signing headers on Polymarket HTTP calls.
5. Run with env loaded: **`./scripts/run.sh`** (sources `.env` from the repo root, then runs `./bot`).

If you build with CMake into `build/`, run `BOT_BINARY=build/bot ./scripts/run.sh` or copy the binary to the repo root.

## Configuration (environment)

| Variable | Default | Purpose |
|----------|---------|---------|
| `POLYMARKET_API_BASE` | `https://gamma-api.polymarket.com/markets` | Gamma REST base URL |
| `POLYMARKET_TAG_ID` | (unset) | Optional Gamma **`tag_id`** query (e.g. browse [tags](https://gamma-api.polymarket.com/tags?limit=50) and pick an `id`). Pulls markets tagged crypto/Bitcoin instead of only the global "top by volume" sort. |
| `POLYMARKET_MARKETS_LIMIT` | `200` | Page size per Gamma request (`1`-`2000`). |
| `POLYMARKET_MARKETS_PAGES` | `1` | How many pages to merge (`offset=0`, `limit`, `offset=limit`, ...). Up to `40`. Use `4` with `LIMIT=500` to scan **~2000** distinct markets per poll when keyword filters match rarely. |
| `POLYMARKET_USE_BUILDER_AUTH` | `1` | For **`gamma-api.polymarket.com`**, Builder HMAC is **not** used on GET by default (public read). Set **`POLYMARKET_BUILDER_ON_GAMMA=1`** if your gateway requires it. |
| `POLYMARKET_API_KEY` | (empty) | Optional bearer token if your gateway needs it |
| `POLY_BUILDER_API_KEY` / `POLY_BUILDER_SECRET` / `POLY_BUILDER_PASSPHRASE` | , | Builder credential triple. adds `POLY_BUILDER_*` HMAC headers (see [docs](https://docs.polymarket.com/builders/api-keys)) |
| `POLYMARKET_USE_BUILDER_AUTH` | `1` | Set `0` to omit builder headers |
| `USE_LLM` | `1` | Set `0` to skip LLM and use market price as `p` |
| `LOCAL_LLM` | `0` | Set `1` to use a local OpenAI-compatible `/v1/chat/completions` endpoint (e.g. Ollama) |
| `LOCAL_LLM_URL` | `http://127.0.0.1:11434/v1/chat/completions` | Ollama-compatible URL. override for other servers |
| `LOCAL_LLM_MODEL` | `llama3.2` | Model name sent in the JSON body (must exist in Ollama / your server) |
| `LOCAL_LLM_API_KEY` | (empty) | Optional `Authorization: Bearer` for servers that require it |
| `LOCAL_LLM_AUTO_START_OLLAMA` | `1` | When `LOCAL_LLM_URL` is `127.0.0.1:11434` or `localhost:11434`, probe Ollama and spawn `ollama serve` if down. set `0` to disable |
| `PROB_CACHE_TTL_SEC` | `300` | Probability cache TTL |
| `POLL_INTERVAL_SEC` | `60` | Loop sleep between scans |
| `PAPER_TRADING` | `1` | `1` = log-only execution |
| `LOG_CSV_PATH` | `bot_signals.csv` | Signal log |

Strategy, filter, and risk knobs: `STRATEGY_*`, `FILTER_*`, `RISK_*` (see `src/main.cpp`). The bot follows an **EV + Kelly** path (`src/strategy.cpp`): expected value per dollar (with fees), fractional Kelly (default quarter Kelly via `STRATEGY_KELLY_FRACTION`), and optional **LLM confidence** gating (`CONFIDENCE:` in the prompt, `LLM_SKIP_LOW_CONFIDENCE`). Each poll prints a **SCAN** summary (TUI status line or stderr when headless): markets scored, final BUY count, skips for low confidence / EV ranking (`SCAN_TOP_BUYS_PER_POLL`). Optional `MODEL_SHRINK_TO_MARKET` blends the model's \(p\) toward the market price (a simple shrinkage toward the "base rate" implied by the book).

**Short-horizon / topic filters (optional)** , Polymarket's feed is mixed (politics years out, crypto dailies, etc.). You can steer toward markets that resolve soon and match topics you care about:

| Variable | Default | Purpose |
|----------|---------|---------|
| `FILTER_MAX_TTL_SEC` | `0` | If &gt; `0`, ignore markets whose resolution is **farther out** than this many seconds when **end time is known**. Markets with **no parsed end date** still pass (Gamma often omits dates). |
| `FILTER_QUESTION_INCLUDE` | (empty) | Comma‑separated substrings. the question must contain **at least one** (case‑insensitive). Example: `bitcoin,btc,ethereum,eth` |
| `FILTER_QUESTION_EXCLUDE` | (empty) | Comma‑separated substrings. if the question contains **any**, it is skipped. Example: `president,2028 election` |
| `FILTER_SHOW_REJECTED` | `0` | Set `1` to log and show in the TUI markets that failed the filters above (debug). Default: rejected markets are **dropped** before signals run. |

Example (≈30‑day horizon + crypto‑ish wording): `FILTER_MAX_TTL_SEC=2592000` and `FILTER_QUESTION_INCLUDE=bitcoin,btc,ethereum,eth,price`.

**~5‑minute "Bitcoin Up or Down" style markets** , use **`FILTER_MIN_TTL_SEC=0`** (defaults to 1h, which **excludes** sub‑hour markets), **`FILTER_MAX_TTL_SEC=300`** (5 minutes), lower **`FILTER_MIN_VOLUME_USD`** (short markets can be thin), and include text like **`up or down`** in **`FILTER_QUESTION_INCLUDE`**. Poll more often (`POLL_INTERVAL_SEC=30`) and shorten **`PROB_CACHE_TTL_SEC`** so cached `p` refreshes. The bot still uses Gamma's `/markets` feed. if you see **no rows**, those markets may be sorted deep in the list, increase **`POLYMARKET_MARKETS_LIMIT`** × **`POLYMARKET_MARKETS_PAGES`** or check titles on [polymarket.com](https://polymarket.com) and adjust **`FILTER_QUESTION_INCLUDE`**.

**No markets at all** , (1) **`endDate` vs `endDateIso`**: we now prefer **`endDate`** and parse **`YYYY-MM-DD`** so TTL filters work. (2) **Builder HMAC** is skipped on **`gamma-api.polymarket.com`** unless **`POLYMARKET_BUILDER_ON_GAMMA=1`**. (3) **`FILTER_MAX_TTL_SEC=300`** with the default feed often yields **zero** matches (most listed markets resolve days or years out). Temporarily raise **`FILTER_MAX_TTL_SEC`** (e.g. **86400**) to confirm the pipeline, or set **`POLYMARKET_TAG_ID`** toward crypto/Bitcoin tags. Ultra‑short "5m" markets may not appear in the same global list as large political markets.

## Logging

CSV columns match the spec: `cache_hit`, `filter_passed`, and full config echoes for offline analysis.

## Offline analytics

```bash
python3 -m venv .venv && source .venv/bin/activate
pip install -r requirements-analytics.txt
python scripts/analytics.py bot_signals.csv
```

## Local LLM (Ollama)

The bot uses **OpenAI-style** chat completions (`POST .../v1/chat/completions`). Easiest path: **[Ollama](https://ollama.com)** , install, run `ollama pull llama3.2` (or another tag matching `LOCAL_LLM_MODEL`). With the default **`LOCAL_LLM_URL`** (`127.0.0.1:11434`), the binary will **start `ollama serve` in the background** if the API is not already up (disable with `LOCAL_LLM_AUTO_START_OLLAMA=0`). Set **`LOCAL_LLM=1`** in `.env`.

Optional: run **`scripts/local_llm_server.py`** with `LOCAL_LLM_GGUF` pointing at a GGUF file to host a model in-process via `llama-cpp-python` (see `requirements-local-llm.txt`). Point `LOCAL_LLM_URL` at that server's `/v1/chat/completions` URL.

## Safety

This is **experimental** software. Use paper trading, small bankroll, and independent backtests before live capital.
