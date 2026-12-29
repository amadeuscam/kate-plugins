"""Google Gemini Generative Language API provider."""

from __future__ import annotations

import json
import urllib.parse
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


class GeminiProvider(BaseProvider):
    """Talks directly to Google Gemini generateContent / streamGenerateContent REST API."""

    name = "gemini"

    def _require_key(self) -> str:
        if not self.api_key:
            raise ProviderError(
                "Missing Gemini API key. Configure it in Settings -> Configure Kate -> Kate Copilot or set GEMINI_API_KEY.",
                status_code=401,
            )
        return self.api_key

    def _headers(self) -> dict[str, str]:
        return {"x-goog-api-key": self._require_key()}

    def _model_path(self, model: str) -> str:
        m = model.strip()
        if m.startswith("models/"):
            return m
        return f"models/{urllib.parse.quote(m, safe='')}"

    @staticmethod
    def _extract_text(data: dict[str, Any]) -> str:
        candidates = data.get("candidates") or []
        if not candidates:
            return ""
        parts = (candidates[0].get("content") or {}).get("parts") or []
        return "".join(str(p.get("text", "")) for p in parts if isinstance(p, dict))

    def complete_fim(self, req: CompletionRequest) -> str:
        system, user = build_fim_messages(req)
        payload = {
            "system_instruction": {"parts": [{"text": system}]},
            "contents": [{"role": "user", "parts": [{"text": user}]}],
            "generationConfig": {
                "temperature": req.temperature,
                "maxOutputTokens": req.max_tokens,
            },
        }
        url = f"{self.base_url}/{self._model_path(req.model)}:generateContent"
        data = http_json(url, payload=payload, headers=self._headers(), timeout=30.0)
        return clean_completion(self._extract_text(data), req.prefix, req.suffix)

    def stream_chat(self, req: ChatRequest) -> Iterator[str]:
        system_parts = [p for p in [req.system_prompt, format_context_block(req.context, include_selection=False)] if p]
        contents: list[dict[str, Any]] = []
        for msg in augment_messages_with_selection(req.messages, req.context):
            role = "model" if msg.role == "assistant" else "user"
            contents.append({"role": role, "parts": [{"text": msg.content}]})

        gen_cfg: dict[str, Any] = {"temperature": req.temperature}
        if req.max_tokens > 0:
            gen_cfg["maxOutputTokens"] = req.max_tokens
        payload: dict[str, Any] = {
            "contents": contents,
            "generationConfig": gen_cfg,
        }
        if system_parts:
            payload["system_instruction"] = {"parts": [{"text": "\n\n".join(system_parts)}]}

        url = f"{self.base_url}/{self._model_path(req.model)}:streamGenerateContent?alt=sse"
        for line in http_stream_lines(url, payload=payload, headers=self._headers()):
            if not line.startswith("data:"):
                continue
            data_str = line[5:].strip()
            if not data_str:
                continue
            try:
                chunk = json.loads(data_str)
            except json.JSONDecodeError:
                continue
            if "error" in chunk:
                err = chunk["error"]
                msg = err.get("message", str(err)) if isinstance(err, dict) else str(err)
                raise ProviderError(msg)
            text = self._extract_text(chunk)
            if text:
                yield text

    def list_models(self) -> list[str]:
        if not self.api_key:
            return []
        try:
            data = http_json(f"{self.base_url}/models", headers=self._headers(), timeout=8.0)
            items = data.get("models") or []
            result = []
            for m in items:
                if not isinstance(m, dict):
                    continue
                methods = m.get("supportedGenerationMethods") or []
                if "generateContent" in methods:
                    name = str(m.get("name", "")).removeprefix("models/")
                    if name:
                        result.append(name)
            return sorted(result)
        except ProviderError:
            return []

    def get_model_context_window(self, model: str) -> int | None:
        if self.api_key and model:
            try:
                data = http_json(f"{self.base_url}/{self._model_path(model)}", headers=self._headers(), timeout=4.0)
                lim = data.get("inputTokenLimit")
                if isinstance(lim, int) and lim > 0:
                    return lim
            except ProviderError:
                pass
        return 1048576
