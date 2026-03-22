#!/usr/bin/env python3
"""
OpenAI-compatible HTTP server for a local GGUF model (no cloud APIs).

Requires: pip install -r requirements-local-llm.txt

Example:
  export LOCAL_LLM_GGUF=$HOME/models/Llama-3.2-3B-Instruct-Q4_K_M.gguf
  uvicorn local_llm_server:app --host 127.0.0.1 --port 11435 --app-dir scripts

Then in .env:
  LOCAL_LLM=1
  LOCAL_LLM_URL=http://127.0.0.1:11435/v1/chat/completions
  LOCAL_LLM_MODEL=local

Ollama users can skip this script: run `ollama serve`, `ollama pull llama3.2`, and set
LOCAL_LLM=1 (default URL targets Ollama).
"""

from __future__ import annotations

import os
from typing import Any

from fastapi import FastAPI
from pydantic import BaseModel

app = FastAPI()


class ChatMessage(BaseModel):
    role: str
    content: str


class ChatRequest(BaseModel):
    model: str
    max_tokens: int | None = 64
    messages: list[ChatMessage]


_llm = None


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


@app.post("/v1/chat/completions")
async def chat(req: ChatRequest) -> dict[str, Any]:
    llm = get_llm()
    msgs = [m.model_dump() for m in req.messages]
    out = llm.create_chat_completion(
        messages=msgs,
        max_tokens=min(req.max_tokens or 64, 512),
    )
    return out
