"""Ollama and llama.cpp local provider (supports native FIM + streaming chat)."""

from __future__ import annotations

import json
import re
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

        options: dict[str, Any] = {"temperature": req.temperature}
        if req.max_tokens > 0:
            options["num_predict"] = req.max_tokens

        max_rounds = int(ctx.get("max_tool_rounds") or 10) if use_tools else 1
        tools_enabled = use_tools
        tool_schemas = tools_for_openai(allow_write=agent_write, include_subagent=not is_subagent) if use_tools else []

        for _round in range(max_rounds):
            payload: dict[str, Any] = {
                "model": req.model,
                "messages": messages,
                "stream": True,
                "options": options,
            }
            if req.reasoning_effort and not inline_edit_mode:
                payload["think"] = False if req.reasoning_effort == "none" else req.reasoning_effort
            if tools_enabled:
                payload["tools"] = tool_schemas

            in_thinking = False
            assistant_text_parts: list[str] = []
            tool_calls: list[dict[str, Any]] = []

            try:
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
                        s_content = str(content)
                        assistant_text_parts.append(s_content)
                        yield s_content
                    if isinstance(msg_obj.get("tool_calls"), list):
                        for tc in msg_obj["tool_calls"]:
                            if isinstance(tc, dict):
                                tool_calls.append(tc)
                    if chunk.get("done"):
                        break
            except ProviderError as exc:
                if tools_enabled and exc.status_code in (400, 404, 422):
                    tools_enabled = False
                    continue
                raise

            if in_thinking:
                yield "\n</think>\n\n"

            if not tool_calls:
                break

            messages.append(
                {
                    "role": "assistant",
                    "content": "".join(assistant_text_parts),
                    "tool_calls": tool_calls,
                }
            )
            for tc in tool_calls:
                fn = tc.get("function") if isinstance(tc.get("function"), dict) else {}
                fn_name = str(fn.get("name") or "")
                raw_args = fn.get("arguments")
                if isinstance(raw_args, dict):
                    parsed_args = raw_args
                elif isinstance(raw_args, str):
                    try:
                        parsed_args = json.loads(raw_args) if raw_args.strip() else {}
                        if not isinstance(parsed_args, dict):
                            parsed_args = {}
                    except json.JSONDecodeError:
                        parsed_args = {}
                else:
                    parsed_args = {}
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
                        "content": json.dumps(result_obj, ensure_ascii=False),
                    }
                )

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
