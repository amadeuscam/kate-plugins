"""Custom rassumfrassum preset for Kate (ty + ruff).

Features:
1. Fixes LSP codeAction in Kate:
   - Caches raw diagnostics per (server, uri) with full `code`, `source`, `data`
     and restores matching diagnostics before forwarding `textDocument/codeAction`.
   - Narrows `context.only` to `["quickfix"]` (and filters unrelated `source.*`
     actions) when Kate doesn't explicitly request `source.*` actions.
2. Exposes a lightweight owner-only Unix domain socket bridge at
   `$XDG_RUNTIME_DIR/kate-lsp-sighelp/<pid>.sock` so Kate's `kate-signature-help`
   plugin can query live `textDocument/signatureHelp` directly against the warm,
   project-indexed `ty` instance in ~1 ms (zero extra LSP processes).
"""

from __future__ import annotations

import asyncio
import atexit
import copy
import json
import os
from pathlib import Path
from typing import Any

from rassumfrassum.frassum import LspLogic, PayloadItem, Server
from rassumfrassum.json import JSON


def _pos_le(a: dict[str, int], b: dict[str, int]) -> bool:
    return (a["line"], a["character"]) <= (b["line"], b["character"])


def _ranges_overlap(r1: dict[str, Any], r2: dict[str, Any]) -> bool:
    return _pos_le(r1["start"], r2["end"]) and _pos_le(r2["start"], r1["end"])


def _lines_overlap(r1: dict[str, Any], r2: dict[str, Any]) -> bool:
    return (
        r1["start"]["line"] <= r2["end"]["line"]
        and r2["start"]["line"] <= r1["end"]["line"]
    )


def _sighelp_socket_dir() -> Path:
    base = os.environ.get("XDG_RUNTIME_DIR") or "/tmp"
    return Path(base) / "kate-lsp-sighelp"


def _pid_alive(pid: int) -> bool:
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True


class KateTyRuffLogic(LspLogic):
    """LspLogic tailored for Kate's DiagnosticsView + SignatureHelp + ty + ruff."""

    def __init__(self, *args: Any, **kwargs: Any) -> None:
        super().__init__(*args, **kwargs)
        self._raw_diags: dict[tuple[int, str], list[dict[str, Any]]] = {}
        self._last_code_action_wants_source = False
        self._sig_server: asyncio.AbstractServer | None = None
        self._sig_sock_path: Path | None = None
        self._sig_started = False

    def _ensure_sighelp_bridge(self) -> None:
        if self._sig_started:
            return
        self._sig_started = True
        try:
            loop = asyncio.get_running_loop()
            loop.create_task(self._start_sighelp_socket())
        except RuntimeError:
            self._sig_started = False

    async def _start_sighelp_socket(self) -> None:
        try:
            sock_dir = _sighelp_socket_dir()
            sock_dir.mkdir(parents=True, exist_ok=True)
            try:
                os.chmod(sock_dir, 0o700)
            except OSError:
                pass

            # Clean stale sockets left behind by dead rass processes
            for entry in sock_dir.glob("*.sock"):
                try:
                    pid = int(entry.stem)
                    if not _pid_alive(pid):
                        entry.unlink(missing_ok=True)
                except (ValueError, OSError):
                    pass

            sock_path = sock_dir / f"{os.getpid()}.sock"
            sock_path.unlink(missing_ok=True)
            self._sig_sock_path = sock_path
            self._sig_server = await asyncio.start_unix_server(
                self._handle_sighelp_client, path=str(sock_path)
            )
            try:
                os.chmod(sock_path, 0o600)
            except OSError:
                pass
            atexit.register(self._cleanup_sighelp_socket)
        except Exception:
            self._sig_server = None

    def _cleanup_sighelp_socket(self) -> None:
        if self._sig_server is not None:
            try:
                self._sig_server.close()
            except Exception:
                pass
            self._sig_server = None
        if self._sig_sock_path is not None:
            try:
                self._sig_sock_path.unlink(missing_ok=True)
            except OSError:
                pass
            self._sig_sock_path = None

    async def _handle_sighelp_client(
        self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter
    ) -> None:
        try:
            raw = await asyncio.wait_for(reader.readline(), timeout=2.0)
            if not raw:
                return
            req = json.loads(raw.decode("utf-8"))
            req_method = str(req.get("method") or "signatureHelp")
            uri = str(req.get("uri") or "")

            if not uri or uri not in self.documents:
                resp: dict[str, Any] = {"matched": False, "result": None}
            elif req_method == "semanticTokens":
                target = next(
                    (
                        s
                        for s in self.servers.values()
                        if isinstance(s.caps.get("semanticTokensProvider"), dict)
                        and bool(s.caps["semanticTokensProvider"].get("full"))
                    ),
                    None,
                )
                if target is None:
                    resp = {"matched": True, "supported": False, "legend": None, "positionEncoding": "utf-16", "result": None}
                else:
                    legend = target.caps["semanticTokensProvider"].get("legend")
                    pos_enc = str(target.caps.get("positionEncoding") or "utf-16")
                    is_err, payload = await asyncio.wait_for(
                        self.request_server(
                            target,
                            "textDocument/semanticTokens/full",
                            {"textDocument": {"uri": uri}},
                        ),
                        timeout=4.0,
                    )
                    resp = {
                        "matched": True,
                        "supported": True,
                        "legend": legend,
                        "positionEncoding": pos_enc,
                        "result": None if is_err else payload,
                    }
            else:
                line = int(req.get("line", 0))
                character = int(req.get("character", 0))
                target = next(
                    (
                        s
                        for s in self.servers.values()
                        if s.caps.get("signatureHelpProvider")
                    ),
                    None,
                )
                if target is None:
                    resp = {"matched": True, "result": None}
                else:
                    is_err, payload = await asyncio.wait_for(
                        self.request_server(
                            target,
                            "textDocument/signatureHelp",
                            {
                                "textDocument": {"uri": uri},
                                "position": {"line": line, "character": character},
                            },
                        ),
                        timeout=2.0,
                    )
                    resp = {"matched": True, "result": None if is_err else payload}

            writer.write((json.dumps(resp, ensure_ascii=False) + "\n").encode("utf-8"))
            await writer.drain()
        except Exception:
            try:
                writer.write(b'{"matched": false, "result": null}\n')
                await writer.drain()
            except Exception:
                pass
        finally:
            try:
                writer.close()
                await writer.wait_closed()
            except Exception:
                pass

    async def on_server_notification(
        self, method: str, params: JSON, source: Server
    ) -> None:
        if method == "textDocument/publishDiagnostics" and (uri := params.get("uri")):
            diags = params.get("diagnostics")
            if isinstance(diags, list):
                self._raw_diags[(id(source), uri)] = copy.deepcopy(diags)
        await super().on_server_notification(method, params, source)

    async def on_server_response(
        self,
        method: str | None,
        request_params: JSON,
        payload: JSON,
        is_error: bool,
        server: Server,
    ) -> None:
        if (
            method == "textDocument/diagnostic"
            and not is_error
            and isinstance(payload, dict)
            and (uri := (request_params.get("textDocument") or {}).get("uri"))
        ):
            items = payload.get("items")
            if isinstance(items, list):
                self._raw_diags[(id(server), uri)] = copy.deepcopy(items)
        await super().on_server_response(
            method, request_params, payload, is_error, server
        )

    async def on_client_notification(self, method: str, params: JSON) -> None:
        if method in ("initialized", "textDocument/didOpen"):
            self._ensure_sighelp_bridge()
        if method == "textDocument/didClose":
            uri = (params.get("textDocument") or {}).get("uri")
            if uri:
                for key in [k for k in self._raw_diags if k[1] == uri]:
                    self._raw_diags.pop(key, None)
        await super().on_client_notification(method, params)

    async def on_client_request(self, method: str, params: JSON, servers: list[Server]):
        if method == "shutdown":
            self._cleanup_sighelp_socket()
        return await super().on_client_request(method, params, servers)

    def _matching_raw_diagnostics(
        self, server: Server, uri: str, req_range: dict[str, Any]
    ) -> list[dict[str, Any]]:
        cached = self._raw_diags.get((id(server), uri), [])
        if not cached or not isinstance(req_range, dict):
            return []
        exact = [
            d
            for d in cached
            if isinstance(d.get("range"), dict) and _ranges_overlap(d["range"], req_range)
        ]
        if exact:
            return copy.deepcopy(exact)
        same_line = [
            d
            for d in cached
            if isinstance(d.get("range"), dict) and _lines_overlap(d["range"], req_range)
        ]
        return copy.deepcopy(same_line)

    def process_request(
        self, method: str, params: JSON, server: Server
    ) -> JSON | None:
        if method == "textDocument/codeAction":
            uri = (params.get("textDocument") or {}).get("uri")
            req_range = params.get("range")
            orig_ctx = params.get("context") or {}
            requested_only = orig_ctx.get("only") or []
            self._last_code_action_wants_source = any(
                isinstance(k, str) and (k == "source" or k.startswith("source."))
                for k in requested_only
            )

            if uri and isinstance(req_range, dict):
                matched = self._matching_raw_diagnostics(server, uri, req_range)
                new_ctx = dict(orig_ctx)
                if matched:
                    new_ctx["diagnostics"] = matched
                else:
                    # Don't leak another server's stripped diagnostics to this server.
                    new_ctx["diagnostics"] = []
                if not requested_only:
                    new_ctx["only"] = ["quickfix"]
                # Copy params so per-server enrichment never leaks across servers.
                params = {**params, "context": new_ctx}
                return params

        return super().process_request(method, params, server)

    def process_responses(
        self,
        method: str,
        items: list[PayloadItem],
    ) -> tuple[JSON | list, bool]:
        res, is_error = super().process_responses(method, items)
        if (
            method == "textDocument/codeAction"
            and not is_error
            and isinstance(res, list)
            and not self._last_code_action_wants_source
        ):
            filtered = [
                act
                for act in res
                if not (
                    isinstance(act, dict)
                    and isinstance(act.get("kind"), str)
                    and act["kind"].startswith("source.")
                )
            ]
            return (filtered, False)
        return (res, is_error)


def servers() -> list[list[str]]:
    """Return ty and ruff language server commands."""
    return [
        ["ty", "server"],
        ["ruff", "server"],
    ]


def logic_class():
    """Return Kate-friendly ty+ruff multiplexing logic."""
    return KateTyRuffLogic
