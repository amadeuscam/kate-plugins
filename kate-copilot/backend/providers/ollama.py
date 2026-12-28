"""Ollama and llama.cpp local provider (supports native FIM + streaming chat)."""

from __future__ import annotations

import json
import re
import time
from collections.abc import Iterator
from typing import Any

from .base import (
    BaseProvider,
    ChatRequest,
    CompletionRequest,
    ProviderError,
    augment_messages_with_selection,
    build_rich_fim_prefix,
    clean_completion,
    format_context_block,
    http_json,
    http_stream_lines,
)


class OllamaProvider(BaseProvider):
    """Talks to Ollama (/api/generate with suffix FIM, /api/chat) or llama.cpp (/infill)."""

    name = "ollama"
    _ctx_cache: dict[tuple[str, str], tuple[float, int | None]] = {}

    def _headers(self) -> dict[str, str]:
        if self.api_key:
            return {"Authorization": f"Bearer {self.api_key}"}
        return {}

    def complete_fim(self, req: CompletionRequest) -> str:
        rich_prefix = build_rich_fim_prefix(req, max_prefix_chars=8000)
        rich_suffix = req.suffix[:2500]
        # Try Ollama native /api/generate with FIM suffix support first.
        payload: dict[str, Any] = {
            "model": req.model,
            "prompt": rich_prefix,
            "suffix": rich_suffix,
            "stream": False,
            "options": {
                "temperature": req.temperature,
                "num_predict": req.max_tokens,
                "stop": ["\n\n\n", "<|endoftext|>", "<|file_sep|>", "<|fim_pad|>"],
            },
        }
        try:
            data = http_json(
                f"{self.base_url}/api/generate",
                payload=payload,
                headers=self._headers(),
                timeout=30.0,
            )
            return clean_completion(str(data.get("response", "")), req.prefix, req.suffix)
        except ProviderError as exc:
            # Fallback for standalone llama-server (/infill endpoint) when /api/generate is 404.
            if exc.status_code != 404:
                raise
            llama_payload = {
                "input_prefix": rich_prefix,
                "input_suffix": rich_suffix,
                "n_predict": req.max_tokens,
                "temperature": req.temperature,
                "stop": ["\n\n\n"],
            }
            data = http_json(
                f"{self.base_url}/infill",
                payload=llama_payload,
                headers=self._headers(),
                timeout=30.0,
            )
            return clean_completion(str(data.get("content", "")), req.prefix, req.suffix)

    def stream_chat(self, req: ChatRequest) -> Iterator[str]:
        messages: list[dict[str, str]] = []
        system_parts = [p for p in [req.system_prompt, format_context_block(req.context, include_selection=False)] if p]
        if system_parts:
            messages.append({"role": "system", "content": "\n\n".join(system_parts)})
        for msg in augment_messages_with_selection(req.messages, req.context):
            messages.append({"role": msg.role, "content": msg.content})

        options: dict[str, Any] = {"temperature": req.temperature}
        if req.max_tokens > 0:
            options["num_predict"] = req.max_tokens
        payload: dict[str, Any] = {
            "model": req.model,
            "messages": messages,
            "stream": True,
            "options": options,
        }
        if req.reasoning_effort and not (req.context or {}).get("inline_edit_mode"):
            payload["think"] = False if req.reasoning_effort == "none" else req.reasoning_effort
        inline_edit_mode = bool((req.context or {}).get("inline_edit_mode"))
        in_thinking = False
        for line in http_stream_lines(
            f"{self.base_url}/api/chat",
            payload=payload,
            headers=self._headers(),
        ):
            if not line.strip():
                continue
            try:
                chunk = json.loads(line)
            except json.JSONDecodeError:
                continue
            if chunk.get("error"):
                raise ProviderError(str(chunk["error"]))
            msg_obj = chunk.get("message") or {}
            thinking = msg_obj.get("thinking") or msg_obj.get("reasoning_content")
            if thinking and not inline_edit_mode:
                if not in_thinking:
                    in_thinking = True
                    yield "<think>\n"
                yield str(thinking)
            content = msg_obj.get("content")
            if content:
                if in_thinking:
                    in_thinking = False
                    yield "\n</think>\n\n"
                yield str(content)
            if chunk.get("done"):
                break
        if in_thinking:
            yield "\n</think>\n"

    def list_models(self) -> list[str]:
        try:
            data = http_json(f"{self.base_url}/api/tags", headers=self._headers(), timeout=5.0)
            models = data.get("models") or []
            return [str(m["name"]) for m in models if isinstance(m, dict) and "name" in m]
        except ProviderError:
            return []

    def get_model_context_window(self, model: str) -> int | None:
        if not model:
            return None
        key = (self.base_url, model)
        now = time.monotonic()
        cached = self._ctx_cache.get(key)
        if cached and (now - cached[0]) < 60.0:
            return cached[1]
        ctx: int | None = None
        try:
            data = http_json(
                f"{self.base_url}/api/show",
                payload={"name": model},
                headers=self._headers(),
                timeout=3.0,
            )
            params = str(data.get("parameters") or "")
            m = re.search(r"num_ctx\s+(\d+)", params)
            if m:
                ctx = int(m.group(1))
            if ctx is None and isinstance(data.get("model_info"), dict):
                for k, v in data["model_info"].items():
                    if k.endswith(".context_length") and isinstance(v, int) and v > 0:
                        ctx = v
                        break
        except ProviderError:
            pass
        self._ctx_cache[key] = (now, ctx)
        return ctx
