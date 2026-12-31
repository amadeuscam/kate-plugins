"""Anthropic Claude Messages API provider."""

from __future__ import annotations

import json
from collections.abc import Iterator
from pathlib import Path
from typing import Any

from .agent_tools import (
    SUBAGENT_TOOL_NAME,
    build_workspace_system_instructions,
    execute_agent_tool,
    run_repo_subagent,
    tools_for_anthropic,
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
        messages: list[dict[str, Any]] = []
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

        max_rounds = int(ctx.get("max_tool_rounds") or 10) if use_tools else 1
        tool_schemas = tools_for_anthropic(allow_write=agent_write, include_subagent=not is_subagent) if use_tools else []

        for _round in range(max_rounds):
            payload: dict[str, Any] = {
                "model": req.model,
                "messages": messages,
                "max_tokens": max_tokens,
                "temperature": req.temperature,
                "stream": True,
            }
            if system_parts:
                payload["system"] = "\n\n".join(system_parts)
            if use_tools:
                payload["tools"] = tool_schemas

            text_parts: list[str] = []
            tool_uses_by_idx: dict[int, dict[str, Any]] = {}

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
                if ev_type == "content_block_start":
                    cb = event.get("content_block") or {}
                    if cb.get("type") == "tool_use":
                        idx = int(event.get("index", 0))
                        tool_uses_by_idx[idx] = {
                            "id": str(cb.get("id") or f"toolu_{_round}_{idx}"),
                            "name": str(cb.get("name") or ""),
                            "input_json": "",
                        }
                elif ev_type == "content_block_delta":
                    delta = event.get("delta") or {}
                    if delta.get("type") == "text_delta" and delta.get("text"):
                        s_text = str(delta["text"])
                        text_parts.append(s_text)
                        yield s_text
                    elif delta.get("type") == "input_json_delta":
                        idx = int(event.get("index", 0))
                        if idx in tool_uses_by_idx and delta.get("partial_json"):
                            tool_uses_by_idx[idx]["input_json"] += str(delta["partial_json"])
                elif ev_type == "error":
                    err = event.get("error") or {}
                    raise ProviderError(str(err.get("message", err)))
                elif ev_type == "message_stop":
                    break

            if not tool_uses_by_idx:
                break

            assistant_blocks: list[dict[str, Any]] = []
            joined_text = "".join(text_parts)
            if joined_text:
                assistant_blocks.append({"type": "text", "text": joined_text})
            tool_results: list[dict[str, Any]] = []
            for idx in sorted(tool_uses_by_idx.keys()):
                tu = tool_uses_by_idx[idx]
                raw_json = tu["input_json"].strip()
                try:
                    parsed_args = json.loads(raw_json) if raw_json else {}
                    if not isinstance(parsed_args, dict):
                        parsed_args = {}
                except json.JSONDecodeError:
                    parsed_args = {}
                assistant_blocks.append(
                    {"type": "tool_use", "id": tu["id"], "name": tu["name"], "input": parsed_args}
                )
                if tu["name"] == SUBAGENT_TOOL_NAME and not is_subagent:
                    result_obj, note = run_repo_subagent(
                        self,
                        req,
                        parsed_args,
                        workspace_dir,
                        active_file_path,
                    )
                else:
                    result_obj, note = execute_agent_tool(
                        tu["name"],
                        parsed_args,
                        workspace_dir,
                        active_file_path,
                        allow_write=agent_write,
                    )
                if note:
                    yield f"\n{note}\n\n"
                tool_results.append(
                    {
                        "type": "tool_result",
                        "tool_use_id": tu["id"],
                        "content": json.dumps(result_obj, ensure_ascii=False),
                    }
                )
            messages.append({"role": "assistant", "content": assistant_blocks})
            messages.append({"role": "user", "content": tool_results})

    def get_model_context_window(self, model: str) -> int | None:
        return 200000
