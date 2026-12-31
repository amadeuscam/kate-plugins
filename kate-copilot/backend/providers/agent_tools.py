"""Workspace-sandboxed repository inspection and editing tools for Kate Copilot.

Supports two safety tiers:
- Read-only repository access (default in Chat mode): `read_file`, `search_code`,
  `find_files`, `list_files`. Lets the LLM inspect any file or symbol across the
  active repository on demand without stuffing the whole repo into the prompt.
- Agent mode (`agent_write=True`): adds `edit_file` and `write_file`.
"""

from __future__ import annotations

import contextvars
import difflib
import fnmatch
import os
import re
import shutil
import subprocess
from pathlib import Path
from typing import Any

_ACTIVE_EDIT_RECORDER: contextvars.ContextVar[list[dict[str, Any]] | None] = contextvars.ContextVar(
    "kate_copilot_edit_recorder", default=None
)


def begin_edit_recording(bucket: list[dict[str, Any]]) -> contextvars.Token[list[dict[str, Any]] | None]:
    return _ACTIVE_EDIT_RECORDER.set(bucket)


def end_edit_recording(token: contextvars.Token[list[dict[str, Any]] | None]) -> None:
    _ACTIVE_EDIT_RECORDER.reset(token)


def _diff_stats_and_range(original: str, updated: str) -> tuple[int, int, int, int]:
    orig_lines = original.splitlines()
    upd_lines = updated.splitlines()
    added = 0
    removed = 0
    first_line: int | None = None
    last_line: int | None = None
    for tag, i1, i2, j1, j2 in difflib.SequenceMatcher(None, orig_lines, upd_lines).get_opcodes():
        if tag == "equal":
            continue
        if tag in ("replace", "insert"):
            added += j2 - j1
            s = j1 + 1
            e = max(s, j2)
        else:
            s = min(max(1, j1 + 1), max(1, len(upd_lines)))
            e = s
        if tag in ("replace", "delete"):
            removed += i2 - i1
        first_line = s if first_line is None else min(first_line, s)
        last_line = e if last_line is None else max(last_line, e)
    return added, removed, first_line or 1, last_line or (first_line or 1)


def _format_line_span(start_line: int, end_line: int) -> str:
    return f"L{start_line}–L{end_line}" if end_line > start_line else f"L{start_line}"


def _record_agent_edit(target: Path, rel: str, existed: bool, original: str, updated: str) -> tuple[int, int, int, int]:
    added, removed, start_line, end_line = _diff_stats_and_range(original, updated)
    bucket = _ACTIVE_EDIT_RECORDER.get()
    if bucket is not None:
        bucket.append(
            {
                "path": str(target.resolve()),
                "rel_path": rel,
                "existed": existed,
                "original": original,
                "updated": updated,
                "added": added,
                "removed": removed,
                "start_line": start_line,
                "end_line": end_line,
            }
        )
    return added, removed, start_line, end_line

SKIP_DIRS = {
    ".git",
    ".hg",
    ".svn",
    ".venv",
    "venv",
    "__pycache__",
    "node_modules",
    ".ruff_cache",
    ".pytest_cache",
    ".mypy_cache",
    ".tox",
    ".nox",
    "build",
    "dist",
    "target",
    ".next",
    ".nuxt",
    ".cache",
}

READ_ONLY_TOOL_NAMES = frozenset({"read_file", "search_code", "find_files", "list_files"})
WRITE_TOOL_NAMES = frozenset({"edit_file", "write_file"})
SUBAGENT_TOOL_NAME = "explore_repo"

EXPLORE_SUBAGENT_TOOL_OPENAI: dict[str, Any] = {
    "type": "function",
    "function": {
        "name": SUBAGENT_TOOL_NAME,
        "description": (
            "Delegate a broad or multi-file repository investigation to an isolated read-only Repo Explorer subagent. "
            "It searches files and reads code in its own context window (without bloating your main chat), "
            "then returns a concise cited report with exact file paths, line numbers, and key excerpts. "
            "Use this for architecture questions or multi-file investigations; use `read_file` directly for a single known file."
        ),
        "parameters": {
            "type": "object",
            "properties": {
                "question": {
                    "type": "string",
                    "description": "Specific research question to investigate across the repository.",
                },
                "focus_subdir": {
                    "type": "string",
                    "description": "Optional subdirectory relative to workspace root to focus the search.",
                },
            },
            "required": ["question"],
        },
    },
}

READ_ONLY_TOOLS_OPENAI: list[dict[str, Any]] = [
    {
        "type": "function",
        "function": {
            "name": "read_file",
            "description": (
                "Read lines from a file inside the workspace/repository. "
                "Use this whenever you need to inspect another file (e.g. imported modules, configs, prompts, tests)."
            ),
            "parameters": {
                "type": "object",
                "properties": {
                    "path": {
                        "type": "string",
                        "description": "Path to the file (relative to workspace root, relative to current file's folder, or unique filename).",
                    },
                    "start_line": {
                        "type": "integer",
                        "description": "Optional 1-based start line (default 1).",
                    },
                    "end_line": {
                        "type": "integer",
                        "description": "Optional 1-based end line inclusive (default 300).",
                    },
                },
                "required": ["path"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "search_code",
            "description": (
                "Search for a text or regex pattern across files in the repository. "
                "Ideal for finding symbol definitions, imports, constants, or usages."
            ),
            "parameters": {
                "type": "object",
                "properties": {
                    "query": {
                        "type": "string",
                        "description": "Text or regular expression to search for.",
                    },
                    "subdir": {
                        "type": "string",
                        "description": "Optional subdirectory relative to workspace root.",
                    },
                    "file_glob": {
                        "type": "string",
                        "description": "Optional filename glob filter such as '*.py' or '*.cpp'.",
                    },
                    "max_results": {
                        "type": "integer",
                        "description": "Maximum matching lines to return (default 40, max 80).",
                    },
                },
                "required": ["query"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "find_files",
            "description": "Find files inside the repository matching a filename or glob pattern (e.g. '*prompt*', '*.py').",
            "parameters": {
                "type": "object",
                "properties": {
                    "pattern": {
                        "type": "string",
                        "description": "Case-insensitive glob or substring pattern to match file names/paths.",
                    },
                    "subdir": {
                        "type": "string",
                        "description": "Optional subdirectory relative to workspace root.",
                    },
                },
                "required": ["pattern"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "list_files",
            "description": "List files inside the workspace or a subdirectory to understand repository structure.",
            "parameters": {
                "type": "object",
                "properties": {
                    "subdir": {
                        "type": "string",
                        "description": "Optional subdirectory relative to workspace root.",
                    },
                },
            },
        },
    },
]

WRITE_TOOLS_OPENAI: list[dict[str, Any]] = [
    {
        "type": "function",
        "function": {
            "name": "edit_file",
            "description": (
                "Edit an existing file inside the workspace by replacing an exact snippet `old_text` "
                "with `new_text`. Prefer this for modifying existing files."
            ),
            "parameters": {
                "type": "object",
                "properties": {
                    "path": {
                        "type": "string",
                        "description": "Path to the file (relative to workspace root or absolute inside workspace).",
                    },
                    "old_text": {
                        "type": "string",
                        "description": "Exact existing text to replace (including indentation).",
                    },
                    "new_text": {
                        "type": "string",
                        "description": "Replacement text.",
                    },
                },
                "required": ["path", "old_text", "new_text"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "write_file",
            "description": "Create a new file or overwrite an entire file inside the workspace.",
            "parameters": {
                "type": "object",
                "properties": {
                    "path": {
                        "type": "string",
                        "description": "Path to the file (relative to workspace root or absolute inside workspace).",
                    },
                    "content": {
                        "type": "string",
                        "description": "Complete file content to write.",
                    },
                },
                "required": ["path", "content"],
            },
        },
    },
]

AGENT_TOOLS_OPENAI: list[dict[str, Any]] = WRITE_TOOLS_OPENAI + READ_ONLY_TOOLS_OPENAI


def tools_for_openai(allow_write: bool, *, include_subagent: bool = True) -> list[dict[str, Any]]:
    base = list(AGENT_TOOLS_OPENAI if allow_write else READ_ONLY_TOOLS_OPENAI)
    if include_subagent:
        base.append(EXPLORE_SUBAGENT_TOOL_OPENAI)
    return base


def tools_for_anthropic(allow_write: bool, *, include_subagent: bool = True) -> list[dict[str, Any]]:
    out: list[dict[str, Any]] = []
    for item in tools_for_openai(allow_write, include_subagent=include_subagent):
        fn = item["function"]
        out.append(
            {
                "name": fn["name"],
                "description": fn["description"],
                "input_schema": fn["parameters"],
            }
        )
    return out


def tools_for_gemini(allow_write: bool, *, include_subagent: bool = True) -> list[dict[str, Any]]:
    decls: list[dict[str, Any]] = []
    for item in tools_for_openai(allow_write, include_subagent=include_subagent):
        fn = item["function"]
        decls.append(
            {
                "name": fn["name"],
                "description": fn["description"],
                "parameters": fn["parameters"],
            }
        )
    return [{"functionDeclarations": decls}]


def _is_within(ws: Path, candidate: Path) -> bool:
    try:
        candidate.relative_to(ws)
        return True
    except ValueError:
        return False


def _iter_workspace_files(base: Path, ws: Path, limit: int = 2000) -> list[Path]:
    """Walk `base` skipping common build/env directories, strictly inside `ws`."""
    found: list[Path] = []
    for root, dirs, files in os.walk(base):
        dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS)
        root_p = Path(root)
        for fname in sorted(files):
            fp = root_p / fname
            if _is_within(ws, fp.resolve()):
                found.append(fp)
                if len(found) >= limit:
                    return found
    return found


def resolve_workspace_path(
    workspace_dir: str,
    raw_path: str,
    active_file_path: str = "",
    *,
    must_exist: bool = False,
) -> Path:
    """Resolve `raw_path` strictly inside `workspace_dir`, preventing path traversal.

    For reads (`must_exist=True`), also checks:
    1. Path relative to `active_file_path`'s directory (common when inspecting local imports like `prompts.py`).
    2. Unique filename match anywhere inside `workspace_dir`.
    """
    ws = Path(workspace_dir).resolve()
    cleaned = (raw_path or "").strip()
    if not cleaned:
        raise ValueError("path is required")

    af: Path | None = None
    if active_file_path:
        cand_af = Path(active_file_path).resolve()
        if _is_within(ws, cand_af):
            af = cand_af
            if cleaned == af.name or cleaned == str(af):
                return af

    p = Path(cleaned)
    direct = p.resolve() if p.is_absolute() else (ws / p).resolve()
    if not _is_within(ws, direct):
        raise ValueError(f"Path outside workspace: {raw_path}")

    if direct.exists() or not must_exist:
        # Even for writes (like edit_file), if direct doesn't exist yet, check sibling of active file.
        if direct.exists() or p.is_absolute():
            return direct
        if af is not None:
            sibling = (af.parent / p).resolve()
            if _is_within(ws, sibling) and sibling.exists():
                return sibling
        if not must_exist:
            return direct

    # 1. Check relative to active file's folder (e.g. rag_system.py importing prompts.py)
    if af is not None and not p.is_absolute():
        sibling = (af.parent / p).resolve()
        if _is_within(ws, sibling) and sibling.exists():
            return sibling

    # 2. If basename or suffix path didn't exist directly, search workspace for a unique match
    if must_exist and not p.is_absolute():
        norm = cleaned.replace("\\", "/").lstrip("./")
        matches: list[Path] = []
        for fp in _iter_workspace_files(ws, ws, limit=2500):
            rel = _display_rel(ws, fp)
            if rel == norm or fp.name == norm or rel.endswith("/" + norm):
                matches.append(fp)
                if len(matches) > 6:
                    break
        if len(matches) == 1:
            return matches[0]
        if len(matches) > 1:
            rels = ", ".join(f"`{_display_rel(ws, m)}`" for m in matches[:5])
            raise FileNotFoundError(f"Multiple files match '{raw_path}': {rels}. Please pass a more specific relative path.")

    return direct


def _display_rel(ws: Path, target: Path) -> str:
    try:
        return str(target.relative_to(ws))
    except ValueError:
        return target.name


def _search_code_in_workspace(
    ws: Path,
    base: Path,
    query: str,
    file_glob: str,
    max_results: int,
) -> tuple[list[dict[str, Any]], bool]:
    """Search files under `base` using ripgrep when available, else pure Python."""
    rg_bin = shutil.which("rg")
    if rg_bin:
        cmd = [
            rg_bin,
            "--line-number",
            "--no-heading",
            "--color=never",
            "--max-filesize=1M",
            "--smart-case",
        ]
        for d in sorted(SKIP_DIRS):
            cmd.extend(["--glob", f"!{d}/**"])
        if file_glob:
            cmd.extend(["--glob", file_glob])
        cmd.extend(["-e", query, str(base)])
        try:
            proc = subprocess.run(
                cmd,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=6.0,
                check=False,
            )
            if proc.returncode in (0, 1):
                matches: list[dict[str, Any]] = []
                truncated = False
                for raw_line in proc.stdout.splitlines():
                    parts = raw_line.split(":", 2)
                    if len(parts) < 3:
                        continue
                    fpath, lineno_s, snippet = parts
                    try:
                        lineno = int(lineno_s)
                    except ValueError:
                        continue
                    rp = Path(fpath).resolve()
                    if not _is_within(ws, rp):
                        continue
                    matches.append(
                        {
                            "path": _display_rel(ws, rp),
                            "line": lineno,
                            "text": snippet.strip()[:260],
                        }
                    )
                    if len(matches) >= max_results:
                        truncated = True
                        break
                return matches, truncated
        except Exception:  # noqa: BLE001
            pass

    # Pure-Python fallback (zero external dependencies)
    try:
        rx = re.compile(query, re.IGNORECASE if query.islower() else 0)
    except re.error:
        rx = re.compile(re.escape(query), re.IGNORECASE)

    matches = []
    truncated = False
    for fp in _iter_workspace_files(base, ws, limit=1500):
        if file_glob and not fnmatch.fnmatch(fp.name, file_glob):
            continue
        try:
            if fp.stat().st_size > 1_000_000:
                continue
            raw = fp.read_bytes()
            if b"\x00" in raw[:512]:
                continue
            text = raw.decode("utf-8", errors="replace")
        except OSError:
            continue
        rel = _display_rel(ws, fp)
        for lineno, line in enumerate(text.splitlines(), 1):
            if rx.search(line):
                matches.append({"path": rel, "line": lineno, "text": line.strip()[:260]})
                if len(matches) >= max_results:
                    return matches, True
    return matches, truncated


def execute_agent_tool(
    name: str,
    args: dict[str, Any],
    workspace_dir: str,
    active_file_path: str = "",
    *,
    allow_write: bool = True,
) -> tuple[dict[str, Any], str]:
    """Execute a workspace tool inside `workspace_dir`.

    Returns `(json_result_for_llm, markdown_status_note_for_ui)`.
    """
    ws = Path(workspace_dir).resolve()

    try:
        if name in WRITE_TOOL_NAMES and not allow_write:
            return (
                {"ok": False, "error": "Write tools are disabled in read-only chat mode. Ask the user to enable Agent mode to edit files directly."},
                "",
            )

        if name == "edit_file":
            target = resolve_workspace_path(workspace_dir, str(args.get("path", "")), active_file_path, must_exist=True)
            if not target.is_file():
                return {"ok": False, "error": f"File not found: {target.name}"}, f"> **Edit error:** `{target.name}` does not exist"
            old_text = str(args.get("old_text", ""))
            new_text = str(args.get("new_text", ""))
            if not old_text:
                return {"ok": False, "error": "old_text must be non-empty"}, "> **Edit error:** `old_text` is empty"
            original = target.read_text(encoding="utf-8")
            count = original.count(old_text)
            if count == 0:
                return (
                    {"ok": False, "error": "old_text not found verbatim in file; call read_file to check exact text."},
                    f"> **Warning:** exact block not found in `{_display_rel(ws, target)}`",
                )
            updated = original.replace(old_text, new_text, 1)
            target.write_text(updated, encoding="utf-8")
            rel = _display_rel(ws, target)
            added, removed, s_line, e_line = _record_agent_edit(target, rel, True, original, updated)
            span = _format_line_span(s_line, e_line)
            return (
                {
                    "ok": True,
                    "path": rel,
                    "replacements": 1,
                    "lines": span,
                    "added": added,
                    "removed": removed,
                    "note": "Diff is already highlighted live in the Kate editor with Keep/Undo controls; summarize concisely without pasting the edited code block in chat.",
                },
                f"> **Edited:** `{rel}` ({span} · +{added} -{removed})",
            )

        if name == "write_file":
            target = resolve_workspace_path(workspace_dir, str(args.get("path", "")), active_file_path, must_exist=False)
            existed = target.is_file()
            original = target.read_text(encoding="utf-8", errors="replace") if existed else ""
            content = str(args.get("content", ""))
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(content, encoding="utf-8")
            rel = _display_rel(ws, target)
            added, removed, s_line, e_line = _record_agent_edit(target, rel, existed, original, content)
            span = _format_line_span(s_line, e_line)
            return (
                {
                    "ok": True,
                    "path": rel,
                    "bytes": len(content.encode("utf-8")),
                    "lines": span,
                    "added": added,
                    "removed": removed,
                    "note": "Diff is already highlighted live in the Kate editor with Keep/Undo controls; summarize concisely without pasting the full file code in chat.",
                },
                f"> **Written:** `{rel}` ({span} · +{added} -{removed})",
            )

        if name == "read_file":
            target = resolve_workspace_path(workspace_dir, str(args.get("path", "")), active_file_path, must_exist=True)
            if not target.is_file():
                return {"ok": False, "error": f"File not found: {args.get('path', '')}"}, f"> **Not found:** `{args.get('path', '')}`"
            raw = target.read_bytes()
            if b"\x00" in raw[:512]:
                rel = _display_rel(ws, target)
                return {"ok": False, "error": f"Binary file cannot be read as text: {rel}"}, f"> **Skipped binary:** `{rel}`"
            lines = raw.decode("utf-8", errors="replace").splitlines()
            start = max(1, int(args.get("start_line") or 1))
            end = min(len(lines), int(args.get("end_line") or 300))
            snippet = "\n".join(lines[start - 1 : end])[:32000]
            rel = _display_rel(ws, target)
            return (
                {"ok": True, "path": rel, "total_lines": len(lines), "start_line": start, "end_line": end, "content": snippet},
                f"> **Read:** `{rel}` (L{start}–L{end})",
            )

        if name == "search_code":
            query = str(args.get("query") or "").strip()
            if not query:
                return {"ok": False, "error": "query is required"}, ""
            subdir = str(args.get("subdir") or "").strip()
            base = resolve_workspace_path(workspace_dir, subdir, "", must_exist=True) if subdir else ws
            if not base.is_dir():
                return {"ok": False, "error": f"Directory not found: {subdir}"}, ""
            file_glob = str(args.get("file_glob") or "").strip()
            max_results = max(1, min(80, int(args.get("max_results") or 40)))
            matches, truncated = _search_code_in_workspace(ws, base, query, file_glob, max_results)
            return (
                {"ok": True, "query": query, "matches": matches, "count": len(matches), "truncated": truncated},
                f"> **Searched:** `{query}` ({len(matches)} matches)",
            )

        if name == "find_files":
            pattern = str(args.get("pattern") or "").strip()
            if not pattern:
                return {"ok": False, "error": "pattern is required"}, ""
            subdir = str(args.get("subdir") or "").strip()
            base = resolve_workspace_path(workspace_dir, subdir, "", must_exist=True) if subdir else ws
            if not base.is_dir():
                return {"ok": False, "error": f"Directory not found: {subdir}"}, ""
            pat_lower = pattern.lower()
            has_glob = any(ch in pat_lower for ch in ("*", "?", "["))
            found: list[str] = []
            for fp in _iter_workspace_files(base, ws, limit=2500):
                rel = _display_rel(ws, fp)
                name_l = fp.name.lower()
                rel_l = rel.lower()
                matched = (
                    fnmatch.fnmatch(name_l, pat_lower) or fnmatch.fnmatch(rel_l, pat_lower)
                    if has_glob
                    else (pat_lower in name_l or pat_lower in rel_l)
                )
                if matched:
                    found.append(rel)
                    if len(found) >= 80:
                        break
            return (
                {"ok": True, "pattern": pattern, "files": found, "truncated": len(found) >= 80},
                f"> **Found:** {len(found)} files matching `{pattern}`",
            )

        if name == "list_files":
            subdir = str(args.get("subdir") or "").strip()
            base = resolve_workspace_path(workspace_dir, subdir, "", must_exist=True) if subdir else ws
            if not base.is_dir():
                return {"ok": False, "error": f"Directory not found: {subdir}"}, ""
            found = [_display_rel(ws, fp) for fp in _iter_workspace_files(base, ws, limit=120)]
            return (
                {"ok": True, "files": found, "truncated": len(found) >= 120},
                f"> **Listed:** {len(found)} files in `{subdir or '.'}`",
            )

        return {"ok": False, "error": f"Unknown tool: {name}"}, f"> **Unknown tool:** `{name}`"
    except Exception as exc:  # noqa: BLE001
        return {"ok": False, "error": str(exc)}, f"> **Error ({name}):** {exc}"


def _compact_repo_snapshot(ws: Path, active_file_path: str = "") -> str:
    """Build a tiny (~100 token) snapshot of top-level entries & sibling files so the LLM knows what exists."""
    lines: list[str] = []
    try:
        top_entries = []
        for entry in sorted(ws.iterdir(), key=lambda p: (not p.is_dir(), p.name.lower())):
            if entry.name in SKIP_DIRS or entry.name.startswith("."):
                continue
            top_entries.append(f"{entry.name}/" if entry.is_dir() else entry.name)
            if len(top_entries) >= 24:
                break
        if top_entries:
            lines.append("- Top-level workspace entries: " + ", ".join(f"`{e}`" for e in top_entries))
    except OSError:
        pass

    if active_file_path:
        try:
            af = Path(active_file_path).resolve()
            if _is_within(ws, af) and af.parent != ws and af.parent.is_dir():
                siblings = []
                for entry in sorted(af.parent.iterdir(), key=lambda p: (not p.is_dir(), p.name.lower())):
                    if entry.name in SKIP_DIRS or entry.name.startswith(".") or entry == af:
                        continue
                    siblings.append(f"{entry.name}/" if entry.is_dir() else entry.name)
                    if len(siblings) >= 18:
                        break
                if siblings:
                    rel_dir = _display_rel(ws, af.parent)
                    lines.append(f"- Sibling entries in `{rel_dir}/`: " + ", ".join(f"`{e}`" for e in siblings))
        except OSError:
            pass
    return "\n".join(lines)


def run_repo_subagent(
    provider: Any,
    parent_req: Any,
    args: dict[str, Any],
    workspace_dir: str,
    active_file_path: str = "",
) -> tuple[dict[str, Any], str]:
    """Run an isolated read-only Repo Explorer subagent using the active provider/model."""
    from .base import ChatMessage, ChatRequest

    question = str(args.get("question") or "").strip()
    if not question:
        return {"ok": False, "error": "question is required"}, ""

    focus_subdir = str(args.get("focus_subdir") or "").strip()
    target_ws = workspace_dir
    if focus_subdir:
        try:
            sub_p = resolve_workspace_path(workspace_dir, focus_subdir, "", must_exist=True)
            if sub_p.is_dir():
                target_ws = str(sub_p)
        except Exception:  # noqa: BLE001
            pass

    sub_max_tokens = 2048
    if getattr(parent_req, "max_tokens", 0) and parent_req.max_tokens > 0:
        sub_max_tokens = min(int(parent_req.max_tokens), 2048)

    sub_system = (
        "You are an isolated Read-Only Repo Explorer Subagent inside Kate Copilot.\n"
        "Your ONLY job is to investigate the repository using `list_files`, `find_files`, `search_code`, and `read_file` "
        "to answer the research question accurately.\n"
        "Rules:\n"
        "- Be thorough but concise: cite exact relative file paths, line numbers, symbol names, and key code snippets.\n"
        "- Do not invent or guess code you have not read.\n"
        "- Output a clean structured summary for the parent assistant."
    )
    sub_req = ChatRequest(
        model=parent_req.model,
        messages=[ChatMessage(role="user", content=question)],
        system_prompt=sub_system,
        context={
            "workspace_dir": target_ws,
            "repo_access": True,
            "agent_write": False,
            "is_subagent": True,
            "max_tool_rounds": 6,
            "active_file": {"path": active_file_path} if active_file_path else {},
        },
        temperature=min(float(getattr(parent_req, "temperature", 0.2)), 0.2),
        max_tokens=sub_max_tokens,
        reasoning_effort="low" if getattr(parent_req, "reasoning_effort", "") else "",
    )

    chunks: list[str] = []
    try:
        for delta in provider.stream_chat(sub_req):
            chunks.append(str(delta))
    except Exception as exc:  # noqa: BLE001
        return {"ok": False, "error": f"Repo Explorer subagent failed: {exc}"}, f"> **Subagent error:** {exc}"

    raw_text = "".join(chunks)
    # Strip subagent <think> blocks and transient "> **Read:**" status notes from the returned report
    cleaned = re.sub(r"<think>[\s\S]*?(?:</think>|$)", "", raw_text)
    report_lines = [
        ln for ln in cleaned.splitlines()
        if not ln.startswith("> **Read:**")
        and not ln.startswith("> **Searched:**")
        and not ln.startswith("> **Found:**")
        and not ln.startswith("> **Listed:**")
    ]
    report = "\n".join(report_lines).strip()[:16000]
    short_q = (question[:72] + "…") if len(question) > 72 else question
    return (
        {
            "ok": True,
            "subagent": "repo_explorer",
            "question": question,
            "report": report or "(No findings reported)",
        },
        f"> **Subagent (Repo Explorer):** *{short_q}*",
    )


def build_workspace_system_instructions(
    workspace_dir: str,
    active_file_path: str = "",
    *,
    allow_write: bool = False,
    include_subagent: bool = True,
) -> str:
    """Return system prompt instructions for repository inspection (and optional direct editing)."""
    ws = Path(workspace_dir).resolve()
    active_hint = ""
    if active_file_path:
        try:
            rel = str(Path(active_file_path).resolve().relative_to(ws))
        except ValueError:
            rel = active_file_path
        active_hint = f"\n- Current active file: `{rel}`."

    snapshot = _compact_repo_snapshot(ws, active_file_path)
    snapshot_block = f"\n{snapshot}" if snapshot else ""
    subagent_hint = (
        "\n- For broad or multi-file questions (architecture, tracing data flow across several files), "
        "call `explore_repo` to delegate investigation to an isolated read-only subagent."
        if include_subagent
        else ""
    )

    if allow_write:
        tools_list = "`read_file`, `search_code`, `find_files`, `list_files`" + (
            ", `explore_repo`" if include_subagent else ""
        ) + ", `edit_file`, `write_file`"
        return (
            "AGENT MODE ACTIVE (repository inspection + direct file editing):\n"
            f"- Workspace root: `{ws}`.{active_hint}{snapshot_block}\n"
            f"- Available tools: {tools_list}.\n"
            "- Whenever you need context from another file, imported module, config, or symbol in the repository, "
            "CALL `read_file`, `search_code`, or `find_files` directly — never say you lack access to repository files."
            f"{subagent_hint}\n"
            "- When the user asks you to change, fix, or create code in a file, USE `edit_file` or `write_file` "
            "directly on the file.\n"
            "- IMPORTANT: Kate immediately highlights your applied diff live inside the editor with Keep / Undo controls. "
            "After using `edit_file` or `write_file`, do NOT paste or repeat the edited code or fenced code blocks in your chat reply "
            "(unless the user explicitly asks to see code in chat) — provide only a short, clear summary of what you changed and why."
        )

    tools_list = "`read_file`, `search_code`, `find_files`, `list_files`" + (
        ", `explore_repo`" if include_subagent else ""
    )
    return (
        "REPOSITORY CONTEXT TOOLS ACTIVE (read-only):\n"
        f"- Workspace root: `{ws}`.{active_hint}{snapshot_block}\n"
        f"- Available read-only tools: {tools_list}.\n"
        "- Whenever you need to inspect another file in the repository (e.g., an imported module like `prompts.py`, "
        "a config file, or a symbol definition), CALL `read_file`, `search_code`, or `find_files` directly instead of "
        f"saying you don't have access or asking the user to paste the file.{subagent_hint}"
    )


def build_agent_system_instructions(workspace_dir: str, active_file_path: str = "") -> str:
    """Backward-compatible wrapper for Agent write mode instructions."""
    return build_workspace_system_instructions(workspace_dir, active_file_path, allow_write=True)
