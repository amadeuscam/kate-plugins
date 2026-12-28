"""OpenAI and OpenAI-compatible provider (OpenAI, OpenRouter, Groq, DeepSeek, llama-server /v1)."""

from __future__ import annotations

import json
import time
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


class OpenAICompatProvider(BaseProvider):
    """Supports OpenAI /v1/chat/completions and any compatible cloud or local server."""

    name = "openai"
    _limits_cache: dict[tuple[str, str], tuple[float, dict[str, int | None]]] = {}

    def _headers(self) -> dict[str, str]:
        headers: dict[str, str] = {}
        if self.api_key:
            headers["Authorization"] = f"Bearer {self.api_key}"
        return headers

    def query_model_limits(self, model: str) -> dict[str, int | None]:
        """Query /models (and llama-server /props) to discover n_ctx and max_output_tokens."""
        cache_key = (self.base_url, model)
        now = time.monotonic()
        cached = self._limits_cache.get(cache_key)
        if cached and (now - cached[0]) < 60.0:
            return cached[1]

        limits: dict[str, int | None] = {"n_ctx": None, "max_output_tokens": None}
        try:
            data = http_json(f"{self.base_url}/models", headers=self._headers(), timeout=4.0)
            items = data.get("data") or []
            matched: dict[str, Any] | None = None
            for m in items:
                if not isinstance(m, dict):
                    continue
                mid = str(m.get("id", ""))
                aliases = m.get("aliases") if isinstance(m.get("aliases"), list) else []
                if mid == model or model in [str(a) for a in aliases]:
                    matched = m
                    break
            if matched is None and len(items) == 1 and isinstance(items[0], dict):
                matched = items[0]
            if matched:
                meta = matched.get("meta") if isinstance(matched.get("meta"), dict) else {}
                top_prov = matched.get("top_provider") if isinstance(matched.get("top_provider"), dict) else {}
                n_ctx = (
                    meta.get("n_ctx")
                    or matched.get("context_length")
                    or matched.get("max_context_length")
                    or top_prov.get("context_length")
                )
                max_out = (
                    matched.get("max_output_tokens")
                    or matched.get("max_completion_tokens")
                    or top_prov.get("max_completion_tokens")
                )
                if isinstance(n_ctx, int) and n_ctx > 0:
                    limits["n_ctx"] = n_ctx
                if isinstance(max_out, int) and max_out > 0:
                    limits["max_output_tokens"] = max_out
        except ProviderError:
            pass

        if limits["n_ctx"] is None and self.base_url.rstrip("/").endswith("/v1"):
            root_url = self.base_url.rstrip("/")[:-3]
            try:
                props = http_json(f"{root_url}/props", headers=self._headers(), timeout=2.0)
                gen = props.get("default_generation_settings")
                if isinstance(gen, dict) and isinstance(gen.get("n_ctx"), int) and gen["n_ctx"] > 0:
                    limits["n_ctx"] = gen["n_ctx"]
            except ProviderError:
                pass

        self._limits_cache[cache_key] = (now, limits)
        return limits

    def get_model_context_window(self, model: str) -> int | None:
        limits = self.query_model_limits(model)
        if limits.get("n_ctx"):
            return limits["n_ctx"]
        m = model.lower()
        if "gpt-4.1" in m:
            return 1047576
        if any(k in m for k in ("gpt-5", "o1", "o3", "o4")):
            return 200000
        if "gpt-4o" in m or "gpt-4-turbo" in m:
            return 128000
        if "deepseek" in m:
            return 131072
        return None

    def complete_fim(self, req: CompletionRequest) -> str:
        system, user = build_fim_messages(req)
        payload = {
            "model": req.model,
            "messages": [
                {"role": "system", "content": system},
                {"role": "user", "content": user},
            ],
            "temperature": req.temperature,
            "max_tokens": req.max_tokens,
            "stream": False,
        }
        data = http_json(
            f"{self.base_url}/chat/completions",
            payload=payload,
            headers=self._headers(),
            timeout=30.0,
        )
        choices = data.get("choices") or []
        if not choices:
            return ""
        content = (choices[0].get("message") or {}).get("content") or ""
        return clean_completion(str(content), req.prefix, req.suffix)

    def stream_chat(self, req: ChatRequest) -> Iterator[str]:
        messages: list[dict[str, str]] = []
        system_parts = [p for p in [req.system_prompt, format_context_block(req.context, include_selection=False)] if p]
        if system_parts:
            messages.append({"role": "system", "content": "\n\n".join(system_parts)})
        for msg in augment_messages_with_selection(req.messages, req.context):
            messages.append({"role": msg.role, "content": msg.content})

        payload: dict[str, Any] = {
            "model": req.model,
            "messages": messages,
            "temperature": req.temperature,
            "stream": True,
        }
        if req.max_tokens > 0:
            payload["max_tokens"] = req.max_tokens
        if req.reasoning_effort and not (req.context or {}).get("inline_edit_mode"):
            payload["reasoning_effort"] = req.reasoning_effort
        # When max_tokens <= 0 (auto), omit max_tokens so llama-server / OpenAI-compatible
        # servers automatically use their configured n_ctx / model maximum output limit.
        inline_edit_mode = bool((req.context or {}).get("inline_edit_mode"))
        in_thinking = False
        emitted_content = False
        finish_reason: str | None = None

        for line in http_stream_lines(
            f"{self.base_url}/chat/completions",
            payload=payload,
            headers=self._headers(),
        ):
            if not line.startswith("data:"):
                continue
            data_str = line[5:].strip()
            if not data_str or data_str == "[DONE]":
                if data_str == "[DONE]":
                    break
                continue
            try:
                chunk = json.loads(data_str)
            except json.JSONDecodeError:
                continue
            if "error" in chunk:
                err = chunk["error"]
                msg = err.get("message", str(err)) if isinstance(err, dict) else str(err)
                raise ProviderError(msg)
            choices = chunk.get("choices") or []
            if not choices:
                continue
            choice0 = choices[0]
            if choice0.get("finish_reason"):
                finish_reason = str(choice0["finish_reason"])
            delta = choice0.get("delta") or {}

            reasoning = delta.get("reasoning_content") or delta.get("reasoning")
            if reasoning and not inline_edit_mode:
                if not in_thinking:
                    in_thinking = True
                    yield "<think>\n"
                yield str(reasoning)

            content = delta.get("content")
            if content:
                if in_thinking:
                    in_thinking = False
                    yield "\n</think>\n\n"
                emitted_content = True
                yield str(content)

        if in_thinking:
            yield "\n</think>\n"
            if not emitted_content and finish_reason == "length":
                yield (
                    "\n*El modelo alcanzó el límite de `max_tokens` durante el razonamiento antes de escribir la respuesta final. "
                    "Puedes aumentar `max_tokens` o reducir el contexto.*"
                )

    def list_models(self) -> list[str]:
        try:
            data = http_json(f"{self.base_url}/models", headers=self._headers(), timeout=8.0)
            items = data.get("data") or []
            loaded: list[str] = []
            others: list[str] = []
            for m in items:
                if not isinstance(m, dict) or "id" not in m:
                    continue
                mid = str(m["id"])
                status = m.get("status")
                if isinstance(status, dict) and status.get("value") == "loaded":
                    loaded.append(mid)
                else:
                    others.append(mid)
            return sorted(loaded) + sorted(others)
        except ProviderError:
            return []
