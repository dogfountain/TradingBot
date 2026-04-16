#!/usr/bin/env python3
"""
OpenAI-compatible HTTP server for a local GGUF model (no cloud APIs).

Requires: pip install -r requirements-local-llm.txt

Example:

  export LOCAL_LLM_GGUF=$HOME/models/Llama-3.2-3B-Instruct-Q4_K_M.gguf
  python scripts/local_llm_server.py --port 11435
  # or: uvicorn local_llm_server:app --host 127.0.0.1 --port 11435 --app-dir scripts

Then in .env:

  LOCAL_LLM=1
  LOCAL_LLM_URL=http://127.0.0.1:11435/v1/chat/completions
  LOCAL_LLM_MODEL=local

Ollama users can skip this script.

Hardening notes:
- Default bind is 127.0.0.1. Exposing this on 0.0.0.0 would let anything on
  the LAN drive inference (and run arbitrary prompts/tokens through your GPU)
  because there is no authentication.
- Request body size is capped via a middleware (``--max-body-bytes``) so a
  runaway client cannot OOM the process.
- ``llm.create_chat_completion`` is offloaded to a thread so FastAPI's async
  event loop keeps serving other requests (and the /healthz probe).
"""

from __future__ import annotations

import argparse
import asyncio
import os
from typing import Any

from fastapi import FastAPI, HTTPException, Request
from fastapi.responses import JSONResponse
from pydantic import BaseModel

app = FastAPI()

_llm = None
_llm_lock = asyncio.Lock()


class ChatMessage(BaseModel):
    role: str
    content: str


class ChatRequest(BaseModel):
    model: str
    max_tokens: int | None = 64
    messages: list[ChatMessage]


DEFAULT_MAX_BODY_BYTES = 1024 * 1024  # 1 MiB
_max_body_bytes = DEFAULT_MAX_BODY_BYTES


@app.middleware("http")
async def limit_body_size(request: Request, call_next):
    cl = request.headers.get("content-length")
    if cl is not None:
        try:
            if int(cl) > _max_body_bytes:
                return JSONResponse(
                    {"error": "request body too large"}, status_code=413
                )
        except ValueError:
            return JSONResponse(
                {"error": "invalid content-length"}, status_code=400
            )
    return await call_next(request)


def get_llm():
    global _llm
    if _llm is not None:
        return _llm
    path = os.environ.get("LOCAL_LLM_GGUF", "").strip()
    if not path:
        raise RuntimeError(
            "Set LOCAL_LLM_GGUF to a .gguf file path, or use Ollama instead."
        )
    try:
        from llama_cpp import Llama
    except ImportError as e:
        raise RuntimeError(
            "Install deps: pip install -r requirements-local-llm.txt"
        ) from e
    _llm = Llama(
        model_path=path,
        n_ctx=int(os.environ.get("LOCAL_LLM_N_CTX", "4096")),
        verbose=False,
    )
    return _llm


@app.get("/healthz")
def healthz() -> dict[str, str]:
    return {"status": "ok"}


@app.post("/v1/chat/completions")
async def chat(req: ChatRequest) -> dict[str, Any]:
    try:
        llm = get_llm()
    except RuntimeError as e:
        raise HTTPException(status_code=503, detail=str(e)) from e

    msgs = [m.model_dump() for m in req.messages]
    max_tokens = min(req.max_tokens or 64, 512)

    # llama-cpp-python's create_chat_completion is synchronous and compute-
    # heavy: block one async worker per request and you effectively
    # serialize the server. Offload to the default thread pool so other
    # endpoints (notably /healthz) stay responsive. The lock ensures only
    # one inference runs at a time because llama_cpp models are not
    # thread-safe.
    async with _llm_lock:
        out = await asyncio.to_thread(
            llm.create_chat_completion, messages=msgs, max_tokens=max_tokens
        )
    return out


def _parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--host", default="127.0.0.1",
                   help="Bind address (default 127.0.0.1)")
    p.add_argument("--port", type=int, default=11435)
    p.add_argument(
        "--max-body-bytes", type=int, default=DEFAULT_MAX_BODY_BYTES,
        help="Reject requests with Content-Length above this (default 1 MiB)",
    )
    return p.parse_args(argv)


def main() -> None:
    global _max_body_bytes
    args = _parse_args()
    _max_body_bytes = args.max_body_bytes
    import uvicorn
    uvicorn.run(app, host=args.host, port=args.port, log_level="info")


if __name__ == "__main__":
    main()
