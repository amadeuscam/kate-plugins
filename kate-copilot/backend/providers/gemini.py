"""Google Gemini Generative Language API provider."""

from __future__ import annotations

import json
import urllib.parse
from collections.abc import Iterator
from pathlib import Path
from typing import Any

from .agent_tools import (
    SUBAGENT_TOOL_NAME,
    build_workspace_system_instructions,
    execute_agent_tool,
    run_repo_subagent,
    tools_for_gemini,
)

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
        ctx = req.context or {}
        inline_edit_mode = bool(ctx.get("inline_edit_mode"))
        is_subagent = bool(ctx.get("is_subagent"))
        agent_write = bool(ctx.get("agent_write")) and not inline_edit_mode and not is_subagent
        repo_access = bool(ctx.get("repo_access", True)) and not inline_edit_mode

        active_file_obj = ctx.get("active_file") if isinstance(ctx.get("active_file"), dict) else {}
        active_file_path = str(active_file_obj.get("path") or "")
        workspace_dir = str(ctx.get("workspace_dir") or "")
        if not workspace_dir and active_file_path:
            workspace_dir = str(Path(active_file_path).parent)
        use_tools = (agent_write or repo_access) and bool(workspace_dir) and Path(workspace_dir).is_dir()

        system_parts = [p for p in [req.system_prompt, format_context_block(req.context, include_selection=False)] if p]
        if use_tools:
            system_parts.append(
                build_workspace_system_instructions(
                    workspace_dir,
                    active_file_path,
                    allow_write=agent_write,
                    include_subagent=not is_subagent,
                )
            )
        contents: list[dict[str, Any]] = []
        for msg in augment_messages_with_selection(req.messages, req.context):
            role = "model" if msg.role == "assistant" else "user"
            contents.append({"role": role, "parts": [{"text": msg.content}]})

        gen_cfg: dict[str, Any] = {"temperature": req.temperature}
        if req.max_tokens > 0:
            gen_cfg["maxOutputTokens"] = req.max_tokens

        max_rounds = int(ctx.get("max_tool_rounds") or 10) if use_tools else 1
        tool_schemas = tools_for_gemini(allow_write=agent_write, include_subagent=not is_subagent) if use_tools else []
        url = f"{self.base_url}/{self._model_path(req.model)}:streamGenerateContent?alt=sse"

        for _round in range(max_rounds):
            payload: dict[str, Any] = {
                "contents": contents,
                "generationConfig": gen_cfg,
            }
            if system_parts:
                payload["system_instruction"] = {"parts": [{"text": "\n\n".join(system_parts)}]}
            if use_tools:
                payload["tools"] = tool_schemas

            model_parts: list[dict[str, Any]] = []
            func_calls: list[dict[str, Any]] = []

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
                candidates = chunk.get("candidates") or []
                if not candidates:
                    continue
                parts = (candidates[0].get("content") or {}).get("parts") or []
                for part in parts:
                    if not isinstance(part, dict):
                        continue
                    if part.get("text"):
                        txt = str(part["text"])
                        model_parts.append({"text": txt})
                        yield txt
                    elif isinstance(part.get("functionCall"), dict):
                        fc = part["functionCall"]
                        model_parts.append({"functionCall": fc})
                        func_calls.append(fc)

            if not func_calls:
                break

            contents.append({"role": "model", "parts": model_parts})
            resp_parts: list[dict[str, Any]] = []
            for fc in func_calls:
                fn_name = str(fc.get("name") or "")
                parsed_args = fc.get("args") if isinstance(fc.get("args"), dict) else {}
                if fn_name == SUBAGENT_TOOL_NAME and not is_subagent:
                    result_obj, note = run_repo_subagent(
                        self,
                        req,
                        parsed_args,
                        workspace_dir,
                        active_file_path,
                    )
                else:
                    result_obj, note = execute_agent_tool(
                        fn_name,
                        parsed_args,
                        workspace_dir,
                        active_file_path,
                        allow_write=agent_write,
                    )
                if note:
                    yield f"\n{note}\n\n"
                resp_parts.append({"functionResponse": {"name": fn_name, "response": result_obj}})
            contents.append({"role": "user", "parts": resp_parts})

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
