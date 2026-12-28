"""OpenAI and OpenAI-compatible provider (OpenAI, OpenRouter, Groq, DeepSeek, llama-server /v1)."""

from __future__ import annotations

import json
from collections.abc import Iterator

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

    def _headers(self) -> dict[str, str]:
        headers: dict[str, str] = {}
        if self.api_key:
            headers["Authorization"] = f"Bearer {self.api_key}"
        return headers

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

        payload = {
            "model": req.model,
            "messages": messages,
            "temperature": req.temperature,
            "max_tokens": req.max_tokens,
            "stream": True,
        }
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
