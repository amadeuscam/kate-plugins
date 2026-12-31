#!/usr/bin/env python3
"""Lightweight local HTTP/SSE backend for Kate Copilot (zero third-party dependencies)."""

from __future__ import annotations

import argparse
import json
import logging
import os
import signal
import sys
import threading
import time
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any
from urllib.parse import parse_qs, urlparse

# Ensure backend directory is on sys.path when invoked as a script.
BACKEND_DIR = Path(__file__).resolve().parent
if str(BACKEND_DIR) not in sys.path:
    sys.path.insert(0, str(BACKEND_DIR))

from config import CONFIG_FILE, load_config, save_config  # noqa: E402
from providers import PROVIDER_CLASSES, create_provider  # noqa: E402
from providers.base import (  # noqa: E402
    ChatMessage,
    ChatRequest,
    CommitMessageRequest,
    CompletionRequest,
    ExtraFileContext,
    InlineEditRequest,
    ProviderError,
    build_commit_message_messages,
    build_inline_edit_messages,
    clean_commit_message,
    clean_inline_edit,
)
from providers.agent_tools import begin_edit_recording, end_edit_recording  # noqa: E402
from providers.github_copilot import get_copilot_lsp_bridge  # noqa: E402

LOG = logging.getLogger("kate-copilot-backend")
BACKEND_VERSION = "0.3.6"


class UsageTracker:
    """Thread-safe session AI usage tracker across all providers."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self.completions_requested = 0
        self.completions_returned = 0
        self.completions_accepted = 0
        self.chat_requests = 0
        self.estimated_input_tokens = 0
        self.estimated_output_tokens = 0
        self.last_provider = ""
        self.last_model = ""

    @staticmethod
    def _approx_tokens(text: str) -> int:
        return max(1, len(text) // 4) if text else 0

    def record_completion(self, provider: str, model: str, prefix: str, suffix: str, completion: str) -> None:
        with self._lock:
            self.completions_requested += 1
            if completion:
                self.completions_returned += 1
            self.estimated_input_tokens += self._approx_tokens(prefix) + self._approx_tokens(suffix)
            self.estimated_output_tokens += self._approx_tokens(completion)
            self.last_provider = provider
            self.last_model = model

    def record_completion_accepted(self) -> None:
        with self._lock:
            self.completions_accepted += 1

    def record_chat(self, provider: str, model: str, input_chars: int, output_chars: int) -> None:
        with self._lock:
            self.chat_requests += 1
            self.estimated_input_tokens += max(1, input_chars // 4) if input_chars else 0
            self.estimated_output_tokens += max(1, output_chars // 4) if output_chars else 0
            self.last_provider = provider
            self.last_model = model

    def snapshot(self) -> dict[str, Any]:
        with self._lock:
            return {
                "completions_requested": self.completions_requested,
                "completions_returned": self.completions_returned,
                "completions_accepted": self.completions_accepted,
                "chat_requests": self.chat_requests,
                "estimated_input_tokens": self.estimated_input_tokens,
                "estimated_output_tokens": self.estimated_output_tokens,
                "total_tokens": self.estimated_input_tokens + self.estimated_output_tokens,
                "last_provider": self.last_provider,
                "last_model": self.last_model,
            }


class CopilotState:
    """Thread-safe shared configuration and usage state."""

    def __init__(self, config_path: Path | None = None, parent_pid: int = 0) -> None:
        self.config_path = config_path or CONFIG_FILE
        self.parent_pid = parent_pid
        self._lock = threading.RLock()
        self._config = load_config(self.config_path)
        self.usage = UsageTracker()

    def get_config(self) -> dict[str, Any]:
        with self._lock:
            # Reload from disk in case the user edited config.json manually.
            self._config = load_config(self.config_path)
            return self._config

    def update_config(self, new_cfg: dict[str, Any]) -> dict[str, Any]:
        with self._lock:
            self._config = save_config(new_cfg, self.config_path)
            return self._config


class CopilotHTTPServer(ThreadingHTTPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self, server_address: tuple[str, int], state: CopilotState) -> None:
        self.state = state
        super().__init__(server_address, CopilotRequestHandler)


class CopilotRequestHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt: str, *args: Any) -> None:
        LOG.info("%s - %s", self.address_string(), fmt % args)

    def _send_json(self, payload: dict[str, Any], status: int = HTTPStatus.OK) -> None:
        body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)

    def _read_json_body(self) -> dict[str, Any]:
        length = int(self.headers.get("Content-Length", "0") or "0")
        if length <= 0:
            return {}
        if length > 8 * 1024 * 1024:
            raise ValueError("Request body too large (> 8 MiB)")
        raw = self.rfile.read(length)
        data = json.loads(raw.decode("utf-8"))
        if not isinstance(data, dict):
            raise ValueError("JSON body must be an object")
        return data

    def do_GET(self) -> None:  # noqa: N802
        parsed = urlparse(self.path)
        path = parsed.path
        state: CopilotState = self.server.state  # type: ignore[attr-defined]

        if path == "/health":
            cfg = state.get_config()
            self._send_json(
                {
                    "status": "ok",
                    "version": BACKEND_VERSION,
                    "pid": os.getpid(),
                    "parent_pid": state.parent_pid,
                    "providers": list(PROVIDER_CLASSES.keys()),
                    "completion": {
                        "enabled": cfg["completion"]["enabled"],
                        "provider": cfg["completion"]["provider"],
                        "model": cfg["completion"]["model"],
                    },
                    "chat": {
                        "provider": cfg["chat"]["provider"],
                        "model": cfg["chat"]["model"],
                    },
                }
            )
            return

        if path == "/config":
            self._send_json(state.get_config())
            return

        if path == "/models":
            qs = parse_qs(parsed.query)
            cfg = state.get_config()
            provider_name = (qs.get("provider") or [cfg["chat"]["provider"]])[0]
            try:
                provider = create_provider(provider_name, cfg)
                models = provider.list_models()
                self._send_json({"provider": provider_name, "models": models})
            except ProviderError as exc:
                self._send_json({"error": str(exc), "models": []}, status=exc.status_code)
            return

        if path == "/model-info":
            qs = parse_qs(parsed.query)
            cfg = state.get_config()
            provider_name = (qs.get("provider") or [cfg["chat"]["provider"]])[0]
            model_name = (qs.get("model") or [cfg["chat"]["model"]])[0]
            try:
                provider = create_provider(provider_name, cfg)
                ctx_win = provider.get_model_context_window(model_name)
                self._send_json(
                    {
                        "provider": provider_name,
                        "model": model_name,
                        "context_window": ctx_win or 0,
                    }
                )
            except ProviderError as exc:
                self._send_json(
                    {"error": str(exc), "provider": provider_name, "model": model_name, "context_window": 0},
                    status=exc.status_code,
                )
            return

        if path == "/copilot/status":
            cfg = state.get_config()
            custom_path = ((cfg.get("providers") or {}).get("github-copilot") or {}).get("base_url") or ""
            try:
                status = get_copilot_lsp_bridge().check_status(custom_path=custom_path)
                self._send_json(status)
            except ProviderError as exc:
                self._send_json({"signed_in": False, "status": "Error", "error": str(exc)}, status=exc.status_code)
            return

        if path == "/usage":
            qs = parse_qs(parsed.query)
            refresh = (qs.get("refresh") or ["0"])[0] in ("1", "true", "yes")
            cfg = state.get_config()
            custom_path = ((cfg.get("providers") or {}).get("github-copilot") or {}).get("base_url") or ""
            uses_gh = (
                cfg["completion"]["provider"] == "github-copilot"
                or cfg["chat"]["provider"] == "github-copilot"
                or refresh
            )
            quota: dict[str, Any] = {"available": False}
            if uses_gh:
                quota = get_copilot_lsp_bridge().check_quota(custom_path=custom_path, force_refresh=refresh)
            self._send_json(
                {
                    "session": state.usage.snapshot(),
                    "copilot_quota": quota,
                    "completion": {
                        "enabled": cfg["completion"]["enabled"],
                        "provider": cfg["completion"]["provider"],
                        "model": cfg["completion"]["model"],
                    },
                    "chat": {
                        "provider": cfg["chat"]["provider"],
                        "model": cfg["chat"]["model"],
                    },
                }
            )
            return

        self._send_json({"error": f"Not found: {path}"}, status=HTTPStatus.NOT_FOUND)

    def do_POST(self) -> None:  # noqa: N802
        parsed = urlparse(self.path)
        path = parsed.path
        state: CopilotState = self.server.state  # type: ignore[attr-defined]

        try:
            body = self._read_json_body()
        except (ValueError, json.JSONDecodeError) as exc:
            self._send_json({"error": f"Invalid JSON payload: {exc}"}, status=HTTPStatus.BAD_REQUEST)
            return

        if path == "/config":
            updated = state.update_config(body)
            self._send_json(updated)
            return

        if path == "/complete":
            self._handle_complete(body, state.get_config())
            return

        if path == "/chat":
            self._handle_chat(body, state.get_config())
            return

        if path == "/edit":
            self._handle_edit(body, state.get_config())
            return

        if path == "/commit-message":
            self._handle_commit_message(body, state.get_config())
            return

        if path == "/copilot/signin":
            cfg = state.get_config()
            custom_path = ((cfg.get("providers") or {}).get("github-copilot") or {}).get("base_url") or ""
            try:
                res = get_copilot_lsp_bridge().start_sign_in(custom_path=custom_path)
                self._send_json(res)
            except ProviderError as exc:
                self._send_json({"error": str(exc)}, status=exc.status_code)
            return

        if path == "/copilot/signout":
            cfg = state.get_config()
            custom_path = ((cfg.get("providers") or {}).get("github-copilot") or {}).get("base_url") or ""
            try:
                res = get_copilot_lsp_bridge().sign_out(custom_path=custom_path)
                self._send_json(res)
            except ProviderError as exc:
                self._send_json({"error": str(exc)}, status=exc.status_code)
            return

        if path == "/usage/accepted":
            state.usage.record_completion_accepted()
            self._send_json({"status": "ok", "session": state.usage.snapshot()})
            return

        if path == "/shutdown":
            self._send_json({"status": "shutting_down"})
            threading.Thread(target=self.server.shutdown, daemon=True).start()
            return

        self._send_json({"error": f"Not found: {path}"}, status=HTTPStatus.NOT_FOUND)

    def _handle_complete(self, body: dict[str, Any], cfg: dict[str, Any]) -> None:
        comp_cfg = cfg["completion"]
        provider_name = str(body.get("provider") or comp_cfg["provider"])
        model = str(body.get("model") or comp_cfg["model"])
        prefix = str(body.get("prefix") or "")
        suffix = str(body.get("suffix") or "")
        full_text = str(body.get("full_text") or "")
        header_text = str(body.get("header_text") or "")
        language = str(body.get("language") or "")
        filename = str(body.get("filename") or "")
        file_path = str(body.get("file_path") or "")
        workspace_dir = str(body.get("workspace_dir") or "")
        cursor_line = int(body.get("cursor_line", 0))
        cursor_col = int(body.get("cursor_col", 0))
        tab_size = int(body.get("tab_size", 4))
        insert_spaces = bool(body.get("insert_spaces", True))
        trigger_kind = int(body.get("trigger_kind", 2))
        max_tokens = int(body.get("max_tokens") or comp_cfg.get("max_tokens", 128))
        temperature = float(body.get("temperature", comp_cfg.get("temperature", 0.1)))

        raw_extra = body.get("extra_files") or []
        extra_files: list[ExtraFileContext] = []
        if isinstance(raw_extra, list):
            for item in raw_extra[:6]:
                if isinstance(item, dict):
                    extra_files.append(
                        ExtraFileContext(
                            filename=str(item.get("filename") or "untitled"),
                            path=str(item.get("path") or ""),
                            language=str(item.get("language") or ""),
                            content=str(item.get("content") or ""),
                        )
                    )

        if not prefix.strip() and not suffix.strip() and not full_text.strip():
            self._send_json({"completion": "", "completions": [], "provider": provider_name, "model": model})
            return

        req = CompletionRequest(
            prefix=prefix,
            suffix=suffix,
            language=language,
            filename=filename,
            file_path=file_path,
            workspace_dir=workspace_dir,
            full_text=full_text,
            header_text=header_text,
            cursor_line=cursor_line,
            cursor_col=cursor_col,
            tab_size=tab_size,
            insert_spaces=insert_spaces,
            trigger_kind=trigger_kind,
            extra_files=extra_files,
            model=model,
            max_tokens=max_tokens,
            temperature=temperature,
        )
        t0 = time.monotonic()
        try:
            provider = create_provider(provider_name, cfg)
            completion_items = provider.complete_fim_items(req)
            completions = [str(it.get("text") or "") for it in completion_items if it.get("text")]
            completion = completions[0] if completions else ""
            state: CopilotState = self.server.state  # type: ignore[attr-defined]
            state.usage.record_completion(provider_name, model, prefix, suffix, completion)
            elapsed_ms = int((time.monotonic() - t0) * 1000)
            self._send_json(
                {
                    "completion": completion,
                    "completions": completions,
                    "completion_items": completion_items,
                    "provider": provider_name,
                    "model": model,
                    "latency_ms": elapsed_ms,
                }
            )
        except ProviderError as exc:
            LOG.warning("Completion error (%s/%s): %s", provider_name, model, exc)
            self._send_json({"error": str(exc), "completion": "", "completions": []}, status=exc.status_code)
        except Exception as exc:  # noqa: BLE001
            LOG.exception("Unexpected error in /complete")
            self._send_json({"error": str(exc), "completion": "", "completions": []}, status=HTTPStatus.INTERNAL_SERVER_ERROR)

    def _handle_chat(self, body: dict[str, Any], cfg: dict[str, Any]) -> None:
        chat_cfg = cfg["chat"]
        provider_name = str(body.get("provider") or chat_cfg["provider"])
        model = str(body.get("model") or chat_cfg["model"])
        raw_messages = body.get("messages") or []
        if not isinstance(raw_messages, list) or not raw_messages:
            self._send_json({"error": "messages list is required"}, status=HTTPStatus.BAD_REQUEST)
            return

        messages = [
            ChatMessage(role=str(m.get("role", "user")), content=str(m.get("content", "")))
            for m in raw_messages
            if isinstance(m, dict)
        ]
        context = body.get("context") if isinstance(body.get("context"), dict) else {}
        raw_max_tokens = body.get("max_tokens")
        resolved_max_tokens = (
            int(raw_max_tokens) if raw_max_tokens is not None else int(chat_cfg.get("max_tokens", 0))
        )
        req = ChatRequest(
            messages=messages,
            system_prompt=str(body.get("system_prompt") or chat_cfg.get("system_prompt", "")),
            model=model,
            max_tokens=resolved_max_tokens,
            temperature=float(body.get("temperature", chat_cfg.get("temperature", 0.3))),
            reasoning_effort=str(body.get("reasoning_effort") if body.get("reasoning_effort") is not None else chat_cfg.get("reasoning_effort", "")),
            context=context,
        )
        stream = bool(body.get("stream", True))

        try:
            provider = create_provider(provider_name, cfg)
        except ProviderError as exc:
            self._send_json({"error": str(exc)}, status=exc.status_code)
            return

        input_chars = sum(len(m.content) for m in messages) + len(json.dumps(context, ensure_ascii=False))
        state: CopilotState = self.server.state  # type: ignore[attr-defined]

        if not stream:
            try:
                full = "".join(provider.stream_chat(req))
                state.usage.record_chat(provider_name, model, input_chars, len(full))
                self._send_json({"content": full, "provider": provider_name, "model": model})
            except ProviderError as exc:
                self._send_json({"error": str(exc)}, status=exc.status_code)
            return

        # Server-Sent Events streaming response
        self.send_response(HTTPStatus.OK)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "close")
        self.end_headers()

        def write_sse(event_data: dict[str, Any]) -> None:
            line = f"data: {json.dumps(event_data, ensure_ascii=False)}\n\n".encode("utf-8")
            self.wfile.write(line)
            self.wfile.flush()

        out_chars = 0
        pending_edits: list[dict[str, Any]] = []
        edit_token = begin_edit_recording(pending_edits)
        try:
            for chunk in provider.stream_chat(req):
                while pending_edits:
                    write_sse({"agent_edit": pending_edits.pop(0)})
                out_chars += len(chunk)
                write_sse({"delta": chunk})
            while pending_edits:
                write_sse({"agent_edit": pending_edits.pop(0)})
            state.usage.record_chat(provider_name, model, input_chars, out_chars)
            write_sse({"done": True, "provider": provider_name, "model": model})
        except (BrokenPipeError, ConnectionResetError):
            LOG.info("Client disconnected during chat stream")
        except ProviderError as exc:
            LOG.warning("Chat stream error (%s/%s): %s", provider_name, model, exc)
            try:
                while pending_edits:
                    write_sse({"agent_edit": pending_edits.pop(0)})
                write_sse({"error": str(exc), "done": True})
            except OSError:
                pass
        except Exception as exc:  # noqa: BLE001
            LOG.exception("Unexpected error in /chat")
            try:
                while pending_edits:
                    write_sse({"agent_edit": pending_edits.pop(0)})
                write_sse({"error": str(exc), "done": True})
            except OSError:
                pass
        finally:
            end_edit_recording(edit_token)

    def _handle_edit(self, body: dict[str, Any], cfg: dict[str, Any]) -> None:
        chat_cfg = cfg["chat"]
        provider_name = str(body.get("provider") or chat_cfg["provider"])
        model = str(body.get("model") or chat_cfg["model"])
        instruction = str(body.get("instruction") or "").strip()
        if not instruction:
            self._send_json({"error": "instruction is required"}, status=HTTPStatus.BAD_REQUEST)
            return

        selected_text = str(body.get("selected_text") or "")
        edit_req = InlineEditRequest(
            instruction=instruction,
            selected_text=selected_text,
            prefix=str(body.get("prefix") or ""),
            suffix=str(body.get("suffix") or ""),
            language=str(body.get("language") or ""),
            filename=str(body.get("filename") or ""),
            file_path=str(body.get("file_path") or ""),
            workspace_dir=str(body.get("workspace_dir") or ""),
            start_line=int(body.get("start_line", 1)),
            end_line=int(body.get("end_line", 1)),
            model=model,
            max_tokens=(
                int(body["max_tokens"])
                if body.get("max_tokens") is not None
                else int(chat_cfg.get("max_tokens", 0))
            ),
            temperature=float(body.get("temperature", 0.2)),
        )
        system_prompt, user_prompt = build_inline_edit_messages(edit_req)
        chat_req = ChatRequest(
            messages=[ChatMessage(role="user", content=user_prompt)],
            system_prompt=system_prompt,
            model=model,
            max_tokens=edit_req.max_tokens,
            temperature=edit_req.temperature,
            context={"inline_edit_mode": True},
        )
        stream = bool(body.get("stream", True))

        try:
            provider = create_provider(provider_name, cfg)
        except ProviderError as exc:
            self._send_json({"error": str(exc)}, status=exc.status_code)
            return

        input_chars = len(system_prompt) + len(user_prompt)
        state: CopilotState = self.server.state  # type: ignore[attr-defined]

        if not stream:
            try:
                raw_full = "".join(provider.stream_chat(chat_req))
                cleaned = clean_inline_edit(raw_full, selected_text)
                state.usage.record_chat(provider_name, model, input_chars, len(raw_full))
                self._send_json({"code": cleaned, "provider": provider_name, "model": model})
            except ProviderError as exc:
                self._send_json({"error": str(exc)}, status=exc.status_code)
            return

        self.send_response(HTTPStatus.OK)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "close")
        self.end_headers()

        def write_sse(event_data: dict[str, Any]) -> None:
            line = f"data: {json.dumps(event_data, ensure_ascii=False)}\n\n".encode("utf-8")
            self.wfile.write(line)
            self.wfile.flush()

        chunks: list[str] = []
        try:
            for chunk in provider.stream_chat(chat_req):
                chunks.append(chunk)
                write_sse({"delta": chunk})
            raw_full = "".join(chunks)
            cleaned = clean_inline_edit(raw_full, selected_text)
            state.usage.record_chat(provider_name, model, input_chars, len(raw_full))
            write_sse({"done": True, "cleaned": cleaned, "provider": provider_name, "model": model})
        except (BrokenPipeError, ConnectionResetError):
            LOG.info("Client disconnected during inline edit stream")
        except ProviderError as exc:
            LOG.warning("Inline edit stream error (%s/%s): %s", provider_name, model, exc)
            try:
                write_sse({"error": str(exc), "done": True})
            except OSError:
                pass
        except Exception as exc:  # noqa: BLE001
            LOG.exception("Unexpected error in /edit")
            try:
                write_sse({"error": str(exc), "done": True})
            except OSError:
                pass

    def _handle_commit_message(self, body: dict[str, Any], cfg: dict[str, Any]) -> None:
        chat_cfg = cfg["chat"]
        provider_name = str(body.get("provider") or chat_cfg["provider"])
        model = str(body.get("model") or chat_cfg["model"])
        diff = str(body.get("diff") or "")
        status_summary = str(body.get("status_summary") or "")
        diff_stat = str(body.get("diff_stat") or "")
        if not diff.strip() and not status_summary.strip() and not diff_stat.strip():
            self._send_json({"error": "No git changes provided to summarize"}, status=HTTPStatus.BAD_REQUEST)
            return

        raw_recent = body.get("recent_commits") or []
        recent_commits = [str(c) for c in raw_recent[:5]] if isinstance(raw_recent, list) else []

        cm_req = CommitMessageRequest(
            diff=diff,
            status_summary=status_summary,
            diff_stat=diff_stat,
            branch=str(body.get("branch") or ""),
            staged_only=bool(body.get("staged_only", True)),
            recent_commits=recent_commits,
            model=model,
            max_tokens=(
                int(body["max_tokens"])
                if body.get("max_tokens") is not None
                else int(chat_cfg.get("max_tokens", 0))
            ),
            temperature=float(body.get("temperature", 0.2)),
        )
        system_prompt, user_prompt = build_commit_message_messages(cm_req)
        chat_req = ChatRequest(
            messages=[ChatMessage(role="user", content=user_prompt)],
            system_prompt=system_prompt,
            model=model,
            max_tokens=cm_req.max_tokens,
            temperature=cm_req.temperature,
            context={"inline_edit_mode": True},
        )

        t0 = time.monotonic()
        try:
            provider = create_provider(provider_name, cfg)
            raw_full = "".join(provider.stream_chat(chat_req))
            cleaned = clean_commit_message(raw_full)
            state: CopilotState = self.server.state  # type: ignore[attr-defined]
            state.usage.record_chat(provider_name, model, len(system_prompt) + len(user_prompt), len(raw_full))
            elapsed_ms = int((time.monotonic() - t0) * 1000)
            if not cleaned:
                self._send_json(
                    {"error": "Model returned an empty commit message", "message": "", "provider": provider_name, "model": model},
                    status=HTTPStatus.BAD_GATEWAY,
                )
                return
            self._send_json(
                {
                    "message": cleaned,
                    "provider": provider_name,
                    "model": model,
                    "latency_ms": elapsed_ms,
                }
            )
        except ProviderError as exc:
            LOG.warning("Commit message error (%s/%s): %s", provider_name, model, exc)
            self._send_json({"error": str(exc), "message": ""}, status=exc.status_code)
        except Exception as exc:  # noqa: BLE001
            LOG.exception("Unexpected error in /commit-message")
            self._send_json({"error": str(exc), "message": ""}, status=HTTPStatus.INTERNAL_SERVER_ERROR)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Kate Copilot local AI backend")
    parser.add_argument("--host", default=None, help="Bind host (default from config or 127.0.0.1)")
    parser.add_argument("--port", type=int, default=None, help="Bind port (default from config or 17432)")
    parser.add_argument("--config", type=Path, default=None, help="Path to config.json")
    parser.add_argument("--parent-pid", type=int, default=0, help="Exit automatically when parent PID terminates")
    parser.add_argument("--log-level", default="INFO", help="Logging level")
    args = parser.parse_args(argv)

    logging.basicConfig(
        level=getattr(logging, args.log_level.upper(), logging.INFO),
        format="%(asctime)s [%(levelname)s] %(name)s: %(message)s",
    )

    state = CopilotState(args.config, parent_pid=args.parent_pid)
    cfg = state.get_config()
    host = args.host or cfg["server"]["host"]
    port = args.port or int(cfg["server"]["port"])

    server = CopilotHTTPServer((host, port), state)

    def _shutdown(signum: int, _frame: Any) -> None:
        LOG.info("Received signal %s, shutting down...", signum)
        threading.Thread(target=server.shutdown, daemon=True).start()

    signal.signal(signal.SIGTERM, _shutdown)
    signal.signal(signal.SIGINT, _shutdown)

    if args.parent_pid > 0:
        def _watch_parent(ppid: int) -> None:
            while True:
                time.sleep(0.5)
                try:
                    os.kill(ppid, 0)
                except ProcessLookupError:
                    LOG.info("Parent process %d exited, shutting down backend...", ppid)
                    server.shutdown()
                    return
                except PermissionError:
                    pass

        threading.Thread(target=_watch_parent, args=(args.parent_pid,), daemon=True).start()

    LOG.info("Kate Copilot backend listening on http://%s:%d", host, port)
    try:
        server.serve_forever()
    finally:
        get_copilot_lsp_bridge().stop()
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
