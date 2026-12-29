"""Anthropic Claude Messages API provider."""

from __future__ import annotations

import json
from collections.abc import Iterator
from typing import Any

from .base import (
    BaseProvider,
    ChatRequest,
    CompletionRequest,
    ProviderError,
    augment_messages_with_selection,
    build_fim_messages,
    clean_completion,
    format_context_block,
    http_json,
    http_stream_lines,
)


class AnthropicProvider(BaseProvider):
    """Talks directly to Anthropic /v1/messages (streaming + non-streaming)."""

    name = "anthropic"
    ANTHROPIC_VERSION = "2023-06-01"

    def _headers(self) -> dict[str, str]:
        if not self.api_key:
            raise ProviderError(
                "Missing Anthropic API key. Configure it in Settings -> Configure Kate -> Kate Copilot or set ANTHROPIC_API_KEY.",
                status_code=401,
            )
        return {
            "x-api-key": self.api_key,
            "anthropic-version": self.ANTHROPIC_VERSION,
        }

    def complete_fim(self, req: CompletionRequest) -> str:
        system, user = build_fim_messages(req)
        payload = {
            "model": req.model,
            "system": system,
            "messages": [{"role": "user", "content": user}],
            "max_tokens": req.max_tokens,
            "temperature": req.temperature,
        }
        data = http_json(
            f"{self.base_url}/messages",
            payload=payload,
            headers=self._headers(),
            timeout=30.0,
        )
        blocks = data.get("content") or []
        text = "".join(
            str(b.get("text", ""))
            for b in blocks
            if isinstance(b, dict) and b.get("type") == "text"
        )
        return clean_completion(text, req.prefix, req.suffix)

    def stream_chat(self, req: ChatRequest) -> Iterator[str]:
        system_parts = [p for p in [req.system_prompt, format_context_block(req.context, include_selection=False)] if p]
        messages: list[dict[str, str]] = []
        for msg in augment_messages_with_selection(req.messages, req.context):
            if msg.role in ("user", "assistant"):
                messages.append({"role": msg.role, "content": msg.content})

        max_tokens = req.max_tokens
        if max_tokens <= 0:
            m = req.model.lower()
            if any(k in m for k in ("claude-4", "claude-sonnet-4", "claude-opus-4", "claude-haiku-4", "3-7")):
                max_tokens = 16384
            elif "3-5" in m:
                max_tokens = 8192
            else:
                max_tokens = 4096

        payload: dict[str, Any] = {
            "model": req.model,
            "messages": messages,
            "max_tokens": max_tokens,
            "temperature": req.temperature,
            "stream": True,
        }
        if system_parts:
            payload["system"] = "\n\n".join(system_parts)

        for line in http_stream_lines(
            f"{self.base_url}/messages",
            payload=payload,
            headers=self._headers(),
        ):
            if not line.startswith("data:"):
                continue
            data_str = line[5:].strip()
            if not data_str:
                continue
            try:
                event = json.loads(data_str)
            except json.JSONDecodeError:
                continue
            ev_type = event.get("type")
            if ev_type == "content_block_delta":
                delta = event.get("delta") or {}
                if delta.get("type") == "text_delta" and delta.get("text"):
                    yield str(delta["text"])
            elif ev_type == "error":
                err = event.get("error") or {}
                raise ProviderError(str(err.get("message", err)))
            elif ev_type == "message_stop":
                break

    def get_model_context_window(self, model: str) -> int | None:
        return 200000
