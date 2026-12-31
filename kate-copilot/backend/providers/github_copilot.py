"""Official GitHub Copilot provider:
- Ghost text inline completions via @github/copilot-language-server (--stdio LSP)
- Context-aware streaming chat via GitHub Copilot CLI (`copilot -p ... --output-format json --stream on`)
"""

from __future__ import annotations

import json
import logging
import os
import re
import shutil
import subprocess
import threading
import time
import urllib.parse
from collections.abc import Iterator
from pathlib import Path
from typing import Any

from .base import (
    BaseProvider,
    ChatRequest,
    CompletionRequest,
    ProviderError,
    format_context_block,
    format_selection_focus_block,
)

LOG = logging.getLogger("kate-copilot.github")

LSP_DEFAULT_DIR = Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local" / "share")) / "kate-copilot" / "lsp"

# Map Kate highlighting modes to LSP languageIds expected by GitHub Copilot.
KATE_TO_LSP_LANG: dict[str, str] = {
    "c++": "cpp",
    "iso c++": "cpp",
    "c": "c",
    "python": "python",
    "javascript": "javascript",
    "javascript react (jsx)": "javascriptreact",
    "typescript": "typescript",
    "typescript react (tsx)": "typescriptreact",
    "rust": "rust",
    "go": "go",
    "java": "java",
    "c#": "csharp",
    "php": "php",
    "ruby": "ruby",
    "html": "html",
    "css": "css",
    "scss": "scss",
    "json": "json",
    "yaml": "yaml",
    "toml": "toml",
    "markdown": "markdown",
    "bash": "shellscript",
    "zsh": "shellscript",
    "cmake": "cmake",
    "sql": "sql",
    "lua": "lua",
    "kotlin": "kotlin",
    "swift": "swift",
    "dockerfile": "dockerfile",
    "xml": "xml",
}


def kate_lang_to_lsp(language: str, filename: str = "") -> str:
    """Convert Kate highlighting mode or filename extension into an LSP languageId."""
    low = (language or "").strip().lower()
    if low in KATE_TO_LSP_LANG:
        return KATE_TO_LSP_LANG[low]
    ext = filename.rsplit(".", 1)[-1].lower() if "." in filename else ""
    ext_map = {
        "cpp": "cpp", "cc": "cpp", "cxx": "cpp", "hpp": "cpp", "hh": "cpp", "h": "cpp",
        "c": "c", "py": "python", "js": "javascript", "jsx": "javascriptreact",
        "ts": "typescript", "tsx": "typescriptreact", "rs": "rust", "go": "go",
        "java": "java", "cs": "csharp", "rb": "ruby", "php": "php", "sh": "shellscript",
        "bash": "shellscript", "json": "json", "yml": "yaml", "yaml": "yaml",
        "md": "markdown", "html": "html", "css": "css", "sql": "sql", "lua": "lua",
        "toml": "toml", "xml": "xml", "kt": "kotlin", "swift": "swift",
    }
    if ext in ext_map:
        return ext_map[ext]
    return low or "plaintext"


def path_to_uri(file_path: str, filename: str = "untitled") -> str:
    """Convert a local path to a file:// URI suitable for LSP."""
    if file_path:
        p = Path(file_path).resolve()
        return p.as_uri()
    safe_name = urllib.parse.quote(filename or "untitled")
    return f"file:///tmp/kate-copilot-untitled/{safe_name}"


def normalize_quota_payload(raw: Any) -> dict[str, Any]:
    """Normalize quota structures returned by Copilot LSP `checkQuota` or Copilot CLI."""
    if not isinstance(raw, dict):
        return {"available": False}

    snapshots = (
        raw.get("quota_snapshots")
        or raw.get("quotaSnapshots")
        or raw.get("snapshots")
        or raw
    )
    if not isinstance(snapshots, dict):
        return {"available": False}

    def _parse_bucket(obj: Any) -> dict[str, Any] | None:
        if not isinstance(obj, dict):
            return None
        unlimited = bool(obj.get("unlimited", False))
        entitlement = obj.get("entitlement")
        if entitlement is None:
            entitlement = obj.get("entitlementRequests") or obj.get("limit") or obj.get("total")
        remaining = obj.get("remaining")
        if remaining is None:
            remaining = obj.get("remainingRequests")
        used = obj.get("used")
        if used is None:
            used = obj.get("usedRequests")
        pct_remaining = obj.get("percent_remaining")
        if pct_remaining is None:
            pct_remaining = obj.get("remainingPercentage") or obj.get("percentRemaining")
        pct_used = obj.get("percent_used")
        if pct_used is None:
            pct_used = obj.get("usedPercentage") or obj.get("percentUsed")

        if pct_remaining is None and entitlement and remaining is not None:
            try:
                ent_f = float(entitlement)
                if ent_f > 0:
                    pct_remaining = max(0.0, min(100.0, (float(remaining) / ent_f) * 100.0))
            except (TypeError, ValueError):
                pass
        if pct_used is None and pct_remaining is not None:
            try:
                pct_used = max(0.0, min(100.0, 100.0 - float(pct_remaining)))
            except (TypeError, ValueError):
                pass
        elif pct_remaining is None and pct_used is not None:
            try:
                pct_remaining = max(0.0, min(100.0, 100.0 - float(pct_used)))
            except (TypeError, ValueError):
                pass

        if used is None and entitlement is not None and remaining is not None:
            try:
                used = max(0, int(entitlement) - int(remaining))
            except (TypeError, ValueError):
                pass

        if not unlimited and pct_used is None and entitlement is None and remaining is None:
            return None

        return {
            "unlimited": unlimited,
            "entitlement": entitlement,
            "remaining": remaining,
            "used": used,
            "percent_used": round(float(pct_used), 1) if pct_used is not None else 0.0,
            "percent_remaining": round(float(pct_remaining), 1) if pct_remaining is not None else (100.0 if unlimited else 0.0),
            "reset_date": str(obj.get("resetDate") or obj.get("reset_date") or raw.get("quota_reset_date") or raw.get("resetDate") or ""),
        }

    buckets: dict[str, dict[str, Any]] = {}
    key_aliases = {
        "premium": ("premium_interactions", "premiumInteractions", "premium", "premium_requests"),
        "chat": ("chat", "chat_interactions"),
        "completions": ("completions", "inline_completions", "code_completions"),
    }
    for canonical, aliases in key_aliases.items():
        for alias in aliases:
            if alias in snapshots:
                parsed = _parse_bucket(snapshots[alias])
                if parsed:
                    buckets[canonical] = parsed
                    break

    # Fallback: top-level percent fields directly on raw
    if not buckets:
        top = _parse_bucket(raw)
        if top:
            buckets["premium"] = top

    reset_date = str(
        raw.get("quota_reset_date")
        or raw.get("quotaResetDate")
        or raw.get("reset_date")
        or raw.get("resetDate")
        or ""
    )
    if not reset_date:
        for b in buckets.values():
            if b.get("reset_date"):
                reset_date = str(b["reset_date"])
                break

    # Pick primary display bucket: premium > chat > completions
    primary_key = "premium" if "premium" in buckets else ("chat" if "chat" in buckets else ("completions" if "completions" in buckets else ""))
    primary = buckets.get(primary_key)

    return {
        "available": bool(buckets),
        "plan": str(raw.get("copilot_plan") or raw.get("plan") or raw.get("sku") or ""),
        "reset_date": reset_date,
        "primary_bucket": primary_key,
        "percent_used": primary["percent_used"] if primary else None,
        "percent_remaining": primary["percent_remaining"] if primary else None,
        "unlimited": primary["unlimited"] if primary else False,
        "buckets": buckets,
    }


def find_copilot_lsp_command(custom_path: str = "") -> list[str] | None:
    """Locate @github/copilot-language-server executable."""
    candidates: list[Path] = []
    if custom_path:
        candidates.append(Path(custom_path).expanduser())
    candidates.extend([
        LSP_DEFAULT_DIR / "node_modules" / ".bin" / "copilot-language-server",
        LSP_DEFAULT_DIR / "node_modules" / "@github" / "copilot-language-server" / "dist" / "language-server.js",
    ])
    which_bin = shutil.which("copilot-language-server")
    if which_bin:
        candidates.append(Path(which_bin))

    for cand in candidates:
        if cand.exists():
            if cand.suffix == ".js":
                node = shutil.which("node") or "node"
                return [node, str(cand), "--stdio"]
            return [str(cand), "--stdio"]
    return None


def find_copilot_cli_binary() -> str | None:
    """Locate official GitHub Copilot CLI binary."""
    local_bin = Path.home() / ".local" / "bin" / "copilot"
    if local_bin.exists() and os.access(local_bin, os.X_OK):
        return str(local_bin)
    return shutil.which("copilot")


def _utf16_col_to_py_col(line_text: str, utf16_col: int) -> int:
    """Convert an LSP UTF-16 code-unit offset on a single line into a Python str index."""
    if utf16_col <= 0:
        return 0
    units = 0
    for idx, ch in enumerate(line_text):
        units += 2 if ord(ch) > 0xFFFF else 1
        if units > utf16_col:
            return idx
        if units == utf16_col:
            return idx + 1
    return len(line_text)


def _range_slice(lines: list[str], s_line: int, s_col: int, e_line: int, e_col: int) -> str:
    """Extract text covered by [s_line:s_col .. e_line:e_col] from splitlines."""
    if s_line > e_line or (s_line == e_line and s_col >= e_col):
        return ""
    if s_line == e_line:
        return lines[s_line][s_col:e_col]
    parts = [lines[s_line][s_col:]]
    for ln in range(s_line + 1, e_line):
        parts.append(lines[ln])
    parts.append(lines[e_line][:e_col])
    return "\n".join(parts)


def normalize_inline_completion_item(
    item: dict[str, Any], full_text: str, cursor_line: int, cursor_col: int
) -> dict[str, Any] | None:
    """Convert an LSP InlineCompletionItem {insertText, range} into a normalized replacement item.

    Preserves the LSP replacement range (including `range.end` past the cursor) so accepting
    a completion overwrites existing trailing characters (e.g. `:`, `)`, `"`) instead of
    duplicating them.
    """
    insert_text = str(item.get("insertText") or "").replace("\r\n", "\n")
    if not insert_text:
        return None

    lines = full_text.split("\n")
    if not lines:
        lines = [""]
    cur_line = max(0, min(cursor_line, len(lines) - 1))
    cur_line_text = lines[cur_line]
    cur_col = max(0, min(cursor_col, len(cur_line_text)))

    rs_line, rs_col = cur_line, cur_col
    re_line, re_col = cur_line, cur_col

    rng = item.get("range")
    if isinstance(rng, dict):
        start = rng.get("start") or {}
        end = rng.get("end") or {}
        raw_s_line = max(0, min(int(start.get("line", cur_line)), len(lines) - 1))
        raw_s_col = _utf16_col_to_py_col(lines[raw_s_line], int(start.get("character", cur_col)))
        raw_e_line = max(raw_s_line, min(int(end.get("line", raw_s_line)), len(lines) - 1))
        raw_e_col = _utf16_col_to_py_col(lines[raw_e_line], int(end.get("character", raw_s_col)))
        if raw_e_line == raw_s_line and raw_e_col < raw_s_col:
            raw_e_col = raw_s_col

        rs_line, rs_col = raw_s_line, raw_s_col
        re_line, re_col = raw_e_line, raw_e_col

        if rs_line == cur_line and rs_col <= cur_col:
            prefix_slice = cur_line_text[rs_col:cur_col]
            if prefix_slice and insert_text.startswith(prefix_slice):
                insert_text = insert_text[len(prefix_slice):]
                rs_col = cur_col
            elif rs_col < cur_col and len(insert_text) > (cur_col - rs_col):
                # If only leading whitespace differs, strip up to cursor_col.
                if prefix_slice.strip() == insert_text[: cur_col - rs_col].strip():
                    insert_text = insert_text[cur_col - rs_col:]
                    rs_col = cur_col
                else:
                    # Trim whatever exact leading characters match to minimize replace range.
                    common = 0
                    limit = min(len(prefix_slice), len(insert_text))
                    while common < limit and prefix_slice[common] == insert_text[common]:
                        common += 1
                    if common > 0:
                        insert_text = insert_text[common:]
                        rs_col += common

        # Ensure end is never before start.
        if (re_line, re_col) < (rs_line, rs_col):
            re_line, re_col = rs_line, rs_col

    if not insert_text:
        return None

    # Drop no-op suggestions whose text equals what is already in the replace range.
    if (re_line, re_col) > (rs_line, rs_col):
        existing = _range_slice(lines, rs_line, rs_col, re_line, re_col)
        if insert_text == existing:
            return None

    return {
        "text": insert_text,
        "replace_start": {"line": rs_line, "character": rs_col},
        "replace_end": {"line": re_line, "character": re_col},
    }


def normalize_inline_item(item: dict[str, Any], full_text: str, cursor_line: int, cursor_col: int) -> str:
    """Convert an LSP InlineCompletionItem {insertText, range} into ghost text starting at cursor."""
    norm = normalize_inline_completion_item(item, full_text, cursor_line, cursor_col)
    return norm["text"] if norm else ""


class CopilotLspBridge:
    """Persistent thread-safe JSON-RPC 2.0 client for @github/copilot-language-server."""

    def __init__(self) -> None:
        self._lock = threading.RLock()
        self._pending_lock = threading.Lock()
        self._write_lock = threading.Lock()
        self._proc: subprocess.Popen[bytes] | None = None
        self._reader_thread: threading.Thread | None = None
        self._next_id = 1
        self._pending: dict[int, tuple[threading.Event, dict[str, Any]]] = {}
        self._initialized = False
        self._custom_path = ""

        # Tracked LSP state
        self._doc_versions: dict[str, int] = {}
        self._doc_texts: dict[str, str] = {}
        self._focused_uri: str = ""
        self._workspace_uris: set[str] = set()
        self._status: dict[str, Any] = {"kind": "Unknown", "message": "", "busy": False}
        self._last_verification_uri: str = "https://github.com/login/device"
        self._last_completion_req_id: int | None = None
        self._cached_quota: dict[str, Any] = {}
        self._cached_quota_ts: float = 0.0

    def ensure_started(self, custom_path: str = "") -> None:
        with self._lock:
            if self._proc is not None and self._proc.poll() is None and self._initialized:
                return
            self._custom_path = custom_path
            cmd = find_copilot_lsp_command(custom_path)
            if not cmd:
                raise ProviderError(
                    "Could not find @github/copilot-language-server. Install it with:\n"
                    f"npm --prefix {LSP_DEFAULT_DIR} install @github/copilot-language-server",
                    status_code=503,
                )
            LOG.info("Starting GitHub Copilot Language Server: %s", " ".join(cmd))
            self._proc = subprocess.Popen(
                cmd,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
            )
            self._initialized = False
            self._doc_versions.clear()
            self._doc_texts.clear()
            self._focused_uri = ""
            self._workspace_uris.clear()
            self._reader_thread = threading.Thread(target=self._reader_loop, daemon=True)
            self._reader_thread.start()

            init_params = {
                "processId": os.getpid(),
                "workspaceFolders": [],
                "capabilities": {
                    "workspace": {"workspaceFolders": True},
                    "window": {"showDocument": {"support": True}},
                },
                "initializationOptions": {
                    "editorInfo": {"name": "Kate", "version": "26.12"},
                    "editorPluginInfo": {"name": "kate-copilot", "version": "0.2.0"},
                },
            }
            self._send_request("initialize", init_params, timeout=15.0)
            self._send_notification("initialized", {})
            self._send_notification("workspace/didChangeConfiguration", {"settings": {}})
            self._initialized = True

    def stop(self) -> None:
        with self._lock:
            proc = self._proc
            self._proc = None
            self._initialized = False
            if proc and proc.poll() is None:
                try:
                    proc.terminate()
                    proc.wait(timeout=2)
                except Exception:
                    proc.kill()

    def _write_message(self, msg: dict[str, Any]) -> None:
        proc = self._proc
        if proc is None or proc.stdin is None or proc.poll() is not None:
            raise ProviderError("Copilot Language Server is not running", status_code=503)
        payload = json.dumps(msg, separators=(",", ":")).encode("utf-8")
        header = f"Content-Length: {len(payload)}\r\n\r\n".encode("ascii")
        with self._write_lock:
            proc.stdin.write(header + payload)
            proc.stdin.flush()

    def _send_notification(self, method: str, params: dict[str, Any]) -> None:
        self._write_message({"jsonrpc": "2.0", "method": method, "params": params})

    def _send_request(self, method: str, params: dict[str, Any], timeout: float = 15.0) -> Any:
        with self._pending_lock:
            req_id = self._next_id
            self._next_id += 1
            ev = threading.Event()
            box: dict[str, Any] = {}
            self._pending[req_id] = (ev, box)

        try:
            self._write_message({"jsonrpc": "2.0", "id": req_id, "method": method, "params": params})
            if not ev.wait(timeout):
                self._send_notification("$/cancelRequest", {"id": req_id})
                raise ProviderError(f"Timed out waiting for LSP response ({method})", status_code=504)
            if "error" in box:
                err = box["error"]
                msg = err.get("message", str(err)) if isinstance(err, dict) else str(err)
                raise ProviderError(f"Copilot LSP ({method}): {msg}", status_code=502)
            return box.get("result")
        finally:
            with self._pending_lock:
                self._pending.pop(req_id, None)

    def _reader_loop(self) -> None:
        proc = self._proc
        if proc is None or proc.stdout is None:
            return
        stdout = proc.stdout
        try:
            while True:
                content_length = 0
                while True:
                    line = stdout.readline()
                    if not line:
                        return
                    if line in (b"\r\n", b"\n"):
                        break
                    decoded = line.decode("ascii", errors="replace").strip()
                    if decoded.lower().startswith("content-length:"):
                        content_length = int(decoded.split(":", 1)[1].strip())
                if content_length <= 0:
                    continue
                body = stdout.read(content_length)
                if not body:
                    return
                try:
                    msg = json.loads(body.decode("utf-8", errors="replace"))
                except json.JSONDecodeError:
                    continue
                self._dispatch_incoming(msg)
        except Exception as exc:  # noqa: BLE001
            LOG.debug("Copilot LSP reader stopped: %s", exc)
        finally:
            with self._pending_lock:
                for ev, box in self._pending.values():
                    box["error"] = {"message": "Copilot LSP closed unexpectedly"}
                    ev.set()
                self._pending.clear()

    def _dispatch_incoming(self, msg: dict[str, Any]) -> None:
        # Response to our request
        if "id" in msg and "method" not in msg:
            req_id = msg["id"]
            with self._pending_lock:
                pair = self._pending.get(req_id)
            if pair:
                ev, box = pair
                if "error" in msg:
                    box["error"] = msg["error"]
                else:
                    box["result"] = msg.get("result")
                ev.set()
            return

        method = msg.get("method", "")
        params = msg.get("params") or {}

        # Server-to-client requests requiring a JSON-RPC reply
        if "id" in msg and method:
            req_id = msg["id"]
            result: Any = None
            if method == "workspace/configuration":
                items = params.get("items") or []
                result = [{} for _ in items]
            elif method == "window/showDocument":
                uri = str(params.get("uri") or "")
                if uri:
                    self._last_verification_uri = uri
                result = {"success": True}
            elif method == "window/showMessageRequest":
                result = None
            try:
                self._write_message({"jsonrpc": "2.0", "id": req_id, "result": result})
            except Exception:
                pass
            return

        # Notifications
        if method == "didChangeStatus":
            with self._pending_lock:
                self._status = dict(params)
        elif method == "didChangeStatus/v2":
            statuses = params.get("statuses") or []
            for st in statuses:
                if isinstance(st, dict) and st.get("category") == "cls":
                    with self._pending_lock:
                        self._status = dict(st)
                    break
        elif method == "window/logMessage":
            LOG.debug("Copilot LSP: %s", params.get("message", ""))

    def _sync_workspace(self, workspace_dir: str) -> None:
        if not workspace_dir:
            return
        uri = Path(workspace_dir).resolve().as_uri()
        with self._lock:
            if uri in self._workspace_uris:
                return
            self._workspace_uris.add(uri)
        name = Path(workspace_dir).name or "workspace"
        self._send_notification(
            "workspace/didChangeWorkspaceFolders",
            {"event": {"added": [{"uri": uri, "name": name}], "removed": []}},
        )

    def _sync_document(self, uri: str, language_id: str, text: str) -> int:
        with self._lock:
            prev_text = self._doc_texts.get(uri)
            if uri not in self._doc_versions:
                version = 1
                self._doc_versions[uri] = version
                self._doc_texts[uri] = text
                opened = False
            elif prev_text == text:
                return self._doc_versions[uri]
            else:
                version = self._doc_versions[uri] + 1
                self._doc_versions[uri] = version
                self._doc_texts[uri] = text
                opened = True

        if not opened:
            self._send_notification(
                "textDocument/didOpen",
                {
                    "textDocument": {
                        "uri": uri,
                        "languageId": language_id,
                        "version": version,
                        "text": text,
                    }
                },
            )
        else:
            self._send_notification(
                "textDocument/didChange",
                {
                    "textDocument": {"uri": uri, "version": version},
                    "contentChanges": [{"text": text}],
                },
            )
        return version

    def check_status(self, custom_path: str = "") -> dict[str, Any]:
        lsp_cmd = find_copilot_lsp_command(custom_path)
        cli_bin = find_copilot_cli_binary()
        if not lsp_cmd:
            return {
                "signed_in": False,
                "status": "MissingLSP",
                "user": "",
                "message": "@github/copilot-language-server is not installed",
                "lsp_available": False,
                "cli_available": bool(cli_bin),
            }
        self.ensure_started(custom_path)
        try:
            res = self._send_request("checkStatus", {"localChecksOnly": False}, timeout=10.0) or {}
        except ProviderError:
            res = {}
        status = str(res.get("status") or self._status.get("kind") or "Unknown")
        user = str(res.get("user") or "")
        signed_in = status in ("OK", "MaybeOK", "Normal") or bool(user)
        return {
            "signed_in": signed_in,
            "status": status,
            "user": user,
            "message": str(self._status.get("message") or ""),
            "lsp_available": True,
            "cli_available": bool(cli_bin),
        }

    def start_sign_in(self, custom_path: str = "") -> dict[str, Any]:
        self.ensure_started(custom_path)
        res = self._send_request("signIn", {}, timeout=15.0) or {}
        user_code = str(res.get("userCode") or "")
        verification_uri = str(res.get("verificationUri") or self._last_verification_uri or "https://github.com/login/device")
        command = res.get("command")

        # Execute the device flow completion command in background so it polls GitHub until user approves.
        if isinstance(command, dict) and command.get("command"):
            def _finish_flow() -> None:
                try:
                    self._send_request(
                        "workspace/executeCommand",
                        {
                            "command": command["command"],
                            "arguments": command.get("arguments") or [],
                        },
                        timeout=300.0,
                    )
                except Exception as exc:  # noqa: BLE001
                    LOG.info("Copilot signIn finishDeviceFlow ended: %s", exc)

            threading.Thread(target=_finish_flow, daemon=True).start()

        return {
            "status": str(res.get("status") or ("PromptUserDeviceFlow" if user_code else "OK")),
            "user": str(res.get("user") or ""),
            "user_code": user_code,
            "verification_uri": verification_uri,
        }

    def check_quota(self, custom_path: str = "", force_refresh: bool = False) -> dict[str, Any]:
        """Query live GitHub Copilot account quota via LSP checkQuota."""
        now = time.monotonic()
        if not force_refresh and self._cached_quota and (now - self._cached_quota_ts) < 60.0:
            return dict(self._cached_quota)
        lsp_cmd = find_copilot_lsp_command(custom_path)
        if not lsp_cmd:
            return {"available": False, "error": "LSP not installed"}
        try:
            self.ensure_started(custom_path)
            res = self._send_request("checkQuota", {}, timeout=8.0)
        except ProviderError as exc:
            return {"available": False, "error": str(exc)}
        parsed = normalize_quota_payload(res)
        self._cached_quota = parsed
        self._cached_quota_ts = now
        return dict(parsed)

    def update_quota_from_cli(self, cli_quota: dict[str, Any]) -> None:
        """Store quota snapshot emitted by Copilot CLI JSON events."""
        parsed = normalize_quota_payload(cli_quota)
        if parsed.get("available"):
            self._cached_quota = parsed
            self._cached_quota_ts = time.monotonic()

    def list_lsp_models(self, custom_path: str = "") -> list[str]:
        """Query live account-scoped models from @github/copilot-language-server."""
        try:
            self.ensure_started(custom_path)
            res = self._send_request("copilot/models", {}, timeout=8.0)
        except ProviderError:
            return []
        raw_items: list[Any] = []
        if isinstance(res, list):
            raw_items = res
        elif isinstance(res, dict):
            raw_items = res.get("models") or res.get("data") or []
        models: list[str] = []
        for item in raw_items:
            if isinstance(item, str) and item.strip():
                models.append(item.strip())
            elif isinstance(item, dict):
                mid = str(item.get("id") or item.get("model") or item.get("name") or "").strip()
                if mid:
                    models.append(mid)
        return models

    def sign_out(self, custom_path: str = "") -> dict[str, Any]:
        self.ensure_started(custom_path)
        res = self._send_request("signOut", {}, timeout=10.0) or {}
        return {"status": str(res.get("status") or "NotSignedIn")}

    def inline_completion_items(self, req: CompletionRequest, custom_path: str = "") -> list[dict[str, Any]]:
        self.ensure_started(custom_path)

        if req.workspace_dir:
            self._sync_workspace(req.workspace_dir)
        elif req.file_path:
            self._sync_workspace(str(Path(req.file_path).resolve().parent))

        # Sync neighbor open files so Copilot's neighbor-tab context engine sees them!
        for ef in req.extra_files[:6]:
            if ef.content:
                ef_uri = path_to_uri(ef.path, ef.filename)
                ef_lang = kate_lang_to_lsp(ef.language, ef.filename)
                self._sync_document(ef_uri, ef_lang, ef.content)

        # Sync active document
        full_text = req.full_text if req.full_text else (req.prefix + req.suffix)
        uri = path_to_uri(req.file_path, req.filename)
        lang_id = kate_lang_to_lsp(req.language, req.filename)
        version = self._sync_document(uri, lang_id, full_text)

        if self._focused_uri != uri:
            self._focused_uri = uri
            self._send_notification("textDocument/didFocus", {"textDocument": {"uri": uri}})

        params = {
            "textDocument": {"uri": uri, "version": version},
            "position": {"line": max(0, req.cursor_line), "character": max(0, req.cursor_col)},
            "context": {"triggerKind": req.trigger_kind},
            "formattingOptions": {
                "tabSize": max(1, req.tab_size),
                "insertSpaces": bool(req.insert_spaces),
            },
        }
        res = self._send_request("textDocument/inlineCompletion", params, timeout=15.0)
        items: list[dict[str, Any]] = []
        if isinstance(res, dict):
            items = res.get("items") or []
        elif isinstance(res, list):
            items = res

        results: list[dict[str, Any]] = []
        seen: set[tuple[str, int, int, int, int]] = set()
        for item in items:
            if not isinstance(item, dict):
                continue
            norm = normalize_inline_completion_item(item, full_text, req.cursor_line, req.cursor_col)
            if not norm:
                continue
            rs = norm["replace_start"]
            re_ = norm["replace_end"]
            key = (norm["text"], rs["line"], rs["character"], re_["line"], re_["character"])
            if key not in seen:
                seen.add(key)
                results.append(norm)
        return results

    def inline_completions(self, req: CompletionRequest, custom_path: str = "") -> list[str]:
        return [item["text"] for item in self.inline_completion_items(req, custom_path=custom_path)]


_LSP_BRIDGE = CopilotLspBridge()


def get_copilot_lsp_bridge() -> CopilotLspBridge:
    return _LSP_BRIDGE


class GitHubCopilotProvider(BaseProvider):
    """Official GitHub Copilot provider (LSP for ghost text, Copilot CLI for chat)."""

    name = "github-copilot"

    def complete_fim(self, req: CompletionRequest) -> str:
        items = self.complete_fim_multi(req)
        return items[0] if items else ""

    def complete_fim_multi(self, req: CompletionRequest) -> list[str]:
        return _LSP_BRIDGE.inline_completions(req, custom_path=self.base_url)

    def complete_fim_items(self, req: CompletionRequest) -> list[dict[str, Any]]:
        return _LSP_BRIDGE.inline_completion_items(req, custom_path=self.base_url)

    def stream_chat(self, req: ChatRequest) -> Iterator[str]:
        cli = find_copilot_cli_binary()
        if not cli:
            raise ProviderError(
                "Could not find the official GitHub Copilot CLI (`copilot`). "
                "Install it or select another provider for Chat.",
                status_code=503,
            )

        is_inline_edit = bool((req.context or {}).get("inline_edit_mode"))

        if is_inline_edit:
            prompt_parts: list[str] = []
            if req.system_prompt:
                prompt_parts.append(req.system_prompt)
            if req.messages:
                prompt_parts.append(req.messages[-1].content)
            full_prompt = "\n\n".join(prompt_parts)
        else:
            # Build structured conversation + Kate editor context for Copilot CLI.
            # Keep background context first, history next, and place the active selection
            # immediately before the current request so Copilot focuses on it.
            prompt_parts = []
            if req.system_prompt:
                prompt_parts.append(req.system_prompt)
            agent_write = bool((req.context or {}).get("agent_write"))
            if agent_write:
                prompt_parts.append(
                    "Agent mode active: you have permission to edit files in the workspace directory. "
                    "Apply the requested changes directly. Kate immediately highlights the diff live in the editor "
                    "with Keep / Undo controls, so do NOT paste or repeat the edited code blocks in your chat reply — "
                    "just briefly summarize what you modified and why."
                )
            else:
                prompt_parts.append(
                    "Chat mode in Kate (no direct disk writes): do NOT attempt to invoke file-writing, "
                    "file-editing, or shell tools. When the user asks to add comments, fix, refactor, or modify "
                    "code, return the resulting code in a Markdown code block (```language ... ```) so the user "
                    "can review it in a diff and approve it with one click in Kate."
                )
            ctx_block = format_context_block(req.context, include_selection=False)
            if ctx_block:
                prompt_parts.append(ctx_block)

            if len(req.messages) > 1:
                hist_lines = ["## Conversation History"]
                for m in req.messages[:-1]:
                    who = "User" if m.role == "user" else "Assistant"
                    hist_lines.append(f"**{who}:**\n{m.content}")
                prompt_parts.append("\n\n".join(hist_lines))

            sel_block = format_selection_focus_block(req.context)
            if sel_block:
                prompt_parts.append(sel_block)

            if req.messages:
                prompt_parts.append(f"## Current Request\n{req.messages[-1].content}")

            full_prompt = "\n\n".join(prompt_parts)

        cmd = [
            cli,
            "-p",
            full_prompt,
            "--output-format",
            "json",
            "--stream",
            "on",
            "--no-color",
            "--no-ask-user",
        ]
        agent_write = bool((req.context or {}).get("agent_write"))
        if is_inline_edit:
            cmd.extend(["--no-custom-instructions", "--deny-tool", "write", "--deny-tool", "shell"])
        elif agent_write:
            cmd.extend(["--allow-tool", "write", "--deny-tool", "shell"])
        else:
            cmd.extend(["--deny-tool", "write", "--deny-tool", "shell"])
        model = (req.model or "").strip()
        if model and model.lower() not in ("auto", "copilot-lsp", "default"):
            cmd.extend(["--model", model])

        if not is_inline_edit:
            workspace_dir = str((req.context or {}).get("workspace_dir") or "").strip()
            if workspace_dir and Path(workspace_dir).is_dir():
                cmd.extend(["--add-dir", workspace_dir])

        proc = subprocess.Popen(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
            errors="replace",
        )

        emitted_any_delta = False
        final_message_fallback = ""
        try:
            assert proc.stdout is not None
            for raw_line in proc.stdout:
                line = raw_line.strip()
                if not line:
                    continue
                try:
                    ev = json.loads(line)
                except json.JSONDecodeError:
                    emitted_any_delta = True
                    yield raw_line
                    continue

                if not isinstance(ev, dict):
                    continue
                ev_type = str(ev.get("type") or "")
                data = ev.get("data") if isinstance(ev.get("data"), dict) else {}

                if ev_type in ("assistant.message_delta", "message_delta", "text_delta"):
                    delta = str(data.get("deltaContent") or data.get("delta") or data.get("content") or ev.get("delta") or "")
                    if delta:
                        emitted_any_delta = True
                        yield delta
                elif ev_type in ("assistant.message", "message"):
                    content = str(data.get("content") or ev.get("content") or "")
                    if content:
                        final_message_fallback = content
                elif ev_type in ("assistant.usage", "result", "usage", "session.usage"):
                    qs = data.get("quotaSnapshots") or ev.get("quotaSnapshots") or data.get("quota_snapshots")
                    if isinstance(qs, dict):
                        _LSP_BRIDGE.update_quota_from_cli({"quota_snapshots": qs})
                    elif isinstance(data.get("quota"), dict):
                        _LSP_BRIDGE.update_quota_from_cli(data["quota"])
                elif ev_type in ("session.error", "error"):
                    err_msg = str(data.get("message") or ev.get("message") or ev.get("error") or "GitHub Copilot CLI error")
                    raise ProviderError(err_msg, status_code=502)

            if not emitted_any_delta and final_message_fallback:
                yield final_message_fallback

            ret = proc.wait(timeout=10)
            if ret != 0 and not emitted_any_delta and not final_message_fallback:
                stderr_out = proc.stderr.read().strip() if proc.stderr else ""
                raise ProviderError(
                    stderr_out or f"GitHub Copilot CLI exited with code {ret}",
                    status_code=502,
                )
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    proc.kill()

    def list_models(self) -> list[str]:
        models: list[str] = ["auto"]
        seen: set[str] = {"auto"}

        def add_many(items: list[str]) -> None:
            for m in items:
                m = m.strip()
                if m and m not in seen:
                    seen.add(m)
                    models.append(m)

        # 1. Live models from authenticated GitHub Copilot Language Server (matches VS Code account)
        add_many(_LSP_BRIDGE.list_lsp_models(custom_path=self.base_url))

        # 2. Dynamic catalog from installed GitHub Copilot CLI (`copilot help config`)
        cli = find_copilot_cli_binary()
        if cli:
            try:
                out = subprocess.check_output(
                    [cli, "help", "config"],
                    stderr=subprocess.STDOUT,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                    timeout=5.0,
                )
                in_model_block = False
                cli_models: list[str] = []
                for line in out.splitlines():
                    if "`model`:" in line:
                        in_model_block = True
                        continue
                    if in_model_block:
                        if not line.strip():
                            break
                        m = re.match(r'^\s*-\s+"([^"]+)"', line)
                        if m:
                            cli_models.append(m.group(1))
                add_many(cli_models)
            except Exception as exc:  # noqa: BLE001
                LOG.debug("Could not parse copilot CLI models: %s", exc)

        return models

    def get_model_context_window(self, model: str) -> int | None:
        m = (model or "").lower()
        if any(k in m for k in ("claude", "o1", "o3", "o4", "gemini")):
            return 200000
        return 128000
