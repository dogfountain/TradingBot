#!/usr/bin/env python3
"""
Optional FastAPI proxy so the C++ bot can call a local HTTP endpoint instead of
vendor APIs directly (useful for Python-only signing or org gateways).

Run: pip install fastapi uvicorn httpx && uvicorn llm_proxy:app --host 127.0.0.1 --port 8765

Point the C++ client at this URL by setting OPENAI_API_URL to
http://127.0.0.1:8765/v1/chat/completions and OPENAI_API_KEY to any non-empty
string (the proxy reads OPENAI_API_KEY from its environment).
"""

from __future__ import annotations

import os
from typing import Any

import httpx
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


@app.post("/v1/chat/completions")
async def chat(req: ChatRequest) -> dict[str, Any]:
    key = os.environ.get("OPENAI_API_KEY", "")
    if not key:
        return {
            "choices": [
                {"message": {"content": "0.5", "role": "assistant"}}
            ]
        }
    payload = req.model_dump()
    async with httpx.AsyncClient(timeout=60.0) as client:
        r = await client.post(
            "https://api.openai.com/v1/chat/completions",
            headers={"Authorization": f"Bearer {key}"},
            json=payload,
        )
        r.raise_for_status()
        return r.json()
