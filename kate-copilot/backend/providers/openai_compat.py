"""OpenAI and OpenAI-compatible provider (OpenAI, OpenRouter, Groq, DeepSeek, llama-server /v1)."""

from __future__ import annotations

import json
import time
from collections.abc import Iterator
from pathlib import Path
from typing import Any

from .agent_tools import (
    SUBAGENT_TOOL_NAME,
    build_workspace_system_instructions,
    execute_agent_tool,
    run_repo_subagent,
    tools_for_openai,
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

        messages: list[dict[str, Any]] = []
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
        if system_parts:
            messages.append({"role": "system", "content": "\n\n".join(system_parts)})
        for msg in augment_messages_with_selection(req.messages, req.context):
            messages.append({"role": msg.role, "content": msg.content})

        max_rounds = int(ctx.get("max_tool_rounds") or 10) if use_tools else 1
        tools_enabled = use_tools
        tool_schemas = tools_for_openai(allow_write=agent_write, include_subagent=not is_subagent) if use_tools else []

        for _round in range(max_rounds):
            payload: dict[str, Any] = {
                "model": req.model,
                "messages": messages,
                "temperature": req.temperature,
                "stream": True,
            }
            if req.max_tokens > 0:
                payload["max_tokens"] = req.max_tokens
            if req.reasoning_effort and not inline_edit_mode:
                payload["reasoning_effort"] = req.reasoning_effort
            if tools_enabled:
                payload["tools"] = tool_schemas
                payload["tool_choice"] = "auto"

            in_thinking = False
            emitted_content = False
            finish_reason: str | None = None
            assistant_text_parts: list[str] = []
            tool_calls_by_idx: dict[int, dict[str, Any]] = {}

            try:
                stream = http_stream_lines(
                    f"{self.base_url}/chat/completions",
                    payload=payload,
                    headers=self._headers(),
                )
                for line in stream:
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
                        s_content = str(content)
                        assistant_text_parts.append(s_content)
                        yield s_content

                    tc_deltas = delta.get("tool_calls")
                    if isinstance(tc_deltas, list):
                        for tc in tc_deltas:
                            if not isinstance(tc, dict):
                                continue
                            idx = int(tc.get("index", 0))
                            entry = tool_calls_by_idx.setdefault(
                                idx,
                                {
                                    "id": f"call_{_round}_{idx}",
                                    "type": "function",
                                    "function": {"name": "", "arguments": ""},
                                },
                            )
                            if tc.get("id"):
                                entry["id"] = str(tc["id"])
                            if tc.get("type"):
                                entry["type"] = str(tc["type"])
                            fn = tc.get("function")
                            if isinstance(fn, dict):
                                if fn.get("name"):
                                    entry["function"]["name"] += str(fn["name"])
                                if fn.get("arguments"):
                                    entry["function"]["arguments"] += str(fn["arguments"])
            except ProviderError as exc:
                # If the server does not support OpenAI `tools` (e.g. llama-server without --jinja), fall back gracefully.
                if tools_enabled and exc.status_code in (400, 404, 422):
                    tools_enabled = False
                    if agent_write:
                        yield (
                            "> *This server/model does not support tool calling (`tools`); replying in normal chat mode.*\n\n"
                        )
                    continue
                raise

            if in_thinking:
                yield "\n</think>\n\n"

            if not tool_calls_by_idx:
                if not emitted_content and finish_reason == "length":
                    yield (
                        "\n*The model reached the `max_tokens` limit during reasoning before writing the final answer. "
                        "You can increase `max_tokens` or reduce the context.*"
                    )
                break

            ordered_calls = [tool_calls_by_idx[i] for i in sorted(tool_calls_by_idx.keys())]
            messages.append(
                {
                    "role": "assistant",
                    "content": "".join(assistant_text_parts) or None,
                    "tool_calls": ordered_calls,
                }
            )

            for call in ordered_calls:
                fn_name = str((call.get("function") or {}).get("name") or "")
                raw_args = str((call.get("function") or {}).get("arguments") or "{}")
                try:
                    parsed_args = json.loads(raw_args) if raw_args.strip() else {}
                    if not isinstance(parsed_args, dict):
                        parsed_args = {}
                except json.JSONDecodeError as exc:
                    parsed_args = {}
                    result_obj: dict[str, Any] = {"ok": False, "error": f"Invalid JSON arguments: {exc}"}
                    note = f"> **Argument error ({fn_name}):** invalid JSON"
                else:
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
                messages.append(
                    {
                        "role": "tool",
                        "tool_call_id": call["id"],
                        "name": fn_name,
                        "content": json.dumps(result_obj, ensure_ascii=False),
                    }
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
