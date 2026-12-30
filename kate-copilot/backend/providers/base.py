"""Base classes and prompt helpers for Kate Copilot AI providers."""

from __future__ import annotations

import json
import re
import urllib.error
import urllib.request
from abc import ABC, abstractmethod
from collections.abc import Iterator
from dataclasses import dataclass, field
from typing import Any


class ProviderError(RuntimeError):
    """Raised when an upstream LLM provider fails."""

    def __init__(self, message: str, status_code: int = 502) -> None:
        super().__init__(message)
        self.status_code = status_code


@dataclass
class ExtraFileContext:
    filename: str
    path: str = ""
    language: str = ""
    content: str = ""


@dataclass
class CompletionRequest:
    prefix: str
    suffix: str
    language: str = ""
    filename: str = ""
    file_path: str = ""
    workspace_dir: str = ""
    full_text: str = ""
    header_text: str = ""
    cursor_line: int = 0
    cursor_col: int = 0
    tab_size: int = 4
    insert_spaces: bool = True
    trigger_kind: int = 2  # 1 = manual/invoked, 2 = automatic
    extra_files: list[ExtraFileContext] = field(default_factory=list)
    model: str = ""
    max_tokens: int = 256
    temperature: float = 0.1


@dataclass
class ChatMessage:
    role: str  # "system" | "user" | "assistant"
    content: str


@dataclass
class ChatRequest:
    messages: list[ChatMessage]
    system_prompt: str = ""
    model: str = ""
    max_tokens: int = 0  # 0 = auto (let API / model metadata decide)
    temperature: float = 0.3
    reasoning_effort: str = ""  # "" = auto, "none", "low", "medium", "high"
    context: dict[str, Any] = field(default_factory=dict)


@dataclass
class InlineEditRequest:
    instruction: str
    selected_text: str = ""
    prefix: str = ""
    suffix: str = ""
    language: str = ""
    filename: str = ""
    file_path: str = ""
    workspace_dir: str = ""
    start_line: int = 1
    end_line: int = 1
    model: str = ""
    max_tokens: int = 0  # 0 = auto (let API / model metadata decide)
    temperature: float = 0.2


@dataclass
class CommitMessageRequest:
    diff: str = ""
    status_summary: str = ""
    diff_stat: str = ""
    branch: str = ""
    staged_only: bool = True
    recent_commits: list[str] = field(default_factory=list)
    model: str = ""
    max_tokens: int = 0  # 0 = auto (avoids cutting off reasoning models mid-thought)
    temperature: float = 0.2


def comment_prefix_for_language(language: str, filename: str = "") -> str:
    """Return a sensible single-line comment marker for a language."""
    lang = (language or "").lower()
    ext = filename.rsplit(".", 1)[-1].lower() if "." in filename else ""
    if any(k in lang for k in ("python", "ruby", "bash", "shell", "sh", "yaml", "toml", "cmake", "perl", "r", "dockerfile")) or ext in (
        "py", "rb", "sh", "bash", "zsh", "yml", "yaml", "toml", "cmake", "mk", "conf",
    ):
        return "#"
    if any(k in lang for k in ("lua", "sql", "haskell", "ada")) or ext in ("lua", "sql", "hs"):
        return "--"
    if any(k in lang for k in ("html", "xml", "svg")) or ext in ("html", "htm", "xml"):
        return "<!--"
    return "//"


def build_rich_fim_prefix(req: CompletionRequest, max_prefix_chars: int = 9000) -> str:
    """Combine related open tabs, top-of-file imports/declarations, and local prefix."""
    comment = comment_prefix_for_language(req.language, req.filename)
    close_comment = " -->" if comment == "<!--" else ""
    parts: list[str] = []

    # Include compact snippets from related open tabs (like VS Code neighbor tabs).
    budget_extra = 2600
    for ef in req.extra_files[:4]:
        if budget_extra <= 0 or not ef.content.strip():
            continue
        snippet = ef.content[: min(900, budget_extra)].rstrip()
        budget_extra -= len(snippet)
        ef_comment = comment_prefix_for_language(ef.language, ef.filename)
        ef_close = " -->" if ef_comment == "<!--" else ""
        commented = "\n".join(f"{ef_comment} {ln}{ef_close}" for ln in snippet.splitlines()[:30])
        parts.append(f"{ef_comment} Related file: {ef.filename}{ef_close}\n{commented}")

    # File metadata header
    if req.filename or req.language:
        meta = f"File: {req.filename or 'untitled'}"
        if req.language:
            meta += f" ({req.language})"
        parts.append(f"{comment} {meta}{close_comment}")

    # Include top-of-file imports/headers when cursor is far down in the file.
    prefix_body = req.prefix[-max_prefix_chars:]
    if req.header_text and req.header_text.strip():
        header_trimmed = req.header_text[:2500].rstrip()
        if header_trimmed and header_trimmed not in prefix_body:
            parts.append(header_trimmed + f"\n{comment} ...{close_comment}")

    parts.append(prefix_body)
    return "\n".join(parts)


def build_fim_messages(req: CompletionRequest) -> tuple[str, str]:
    """Build high-precision Fill-in-the-Middle messages for chat-based cloud/local models."""
    system = (
        "You are an expert inline code completion engine (like GitHub Copilot) integrated in Kate.\n"
        "You receive the surrounding code of the active file (with imports and related open tabs) "
        "and a <CURSOR> marker indicating the exact insertion point.\n"
        "Rules:\n"
        "1. Output ONLY the exact code to insert at <CURSOR>.\n"
        "2. Do NOT wrap output in markdown fences (```), do NOT add explanations or comments about what you did.\n"
        "3. Do NOT repeat text already present immediately before or after <CURSOR>.\n"
        "4. Respect the file's exact indentation, naming conventions, types, and imports.\n"
        "5. Prefer completing the current statement, expression, or logical block cleanly (1 to 12 lines).\n"
        "6. If no completion makes sense, output an empty string."
    )

    sections: list[str] = []
    if req.extra_files:
        rel_blocks = []
        for ef in req.extra_files[:4]:
            if ef.content.strip():
                rel_blocks.append(f"--- Related open file: {ef.filename} ({ef.language}) ---\n{ef.content[:1400]}")
        if rel_blocks:
            sections.append("\n\n".join(rel_blocks))

    file_desc = f"Active file: {req.filename or 'untitled'}"
    if req.language:
        file_desc += f" | Language: {req.language}"
    if req.cursor_line >= 0:
        file_desc += f" | Cursor: line {req.cursor_line + 1}, col {req.cursor_col + 1}"

    prefix = req.prefix[-8000:]
    suffix = req.suffix[:2500]
    header_part = ""
    if req.header_text and req.header_text.strip():
        hdr = req.header_text[:2500].rstrip()
        if hdr and hdr not in prefix:
            header_part = f"{hdr}\n// ... (lines omitted) ...\n"

    sections.append(f"--- {file_desc} ---\n{header_part}{prefix}<CURSOR>{suffix}")
    user = "\n\n".join(sections)
    return system, user


def clean_completion(text: str, prefix: str = "", suffix: str = "") -> str:
    """Strip accidental markdown fences and redundant overlap from completions."""
    if not text:
        return ""
    cleaned = text.replace("\r\n", "\n")

    # Strip leading/trailing markdown fences if a chat model ignored instructions.
    fence_match = re.match(r"^\s*```[a-zA-Z0-9_+-]*\n(.*?)\n?```\s*$", cleaned, re.DOTALL)
    if fence_match:
        cleaned = fence_match.group(1)
    else:
        cleaned = re.sub(r"^```[a-zA-Z0-9_+-]*\n", "", cleaned)
        cleaned = re.sub(r"\n?```\s*$", "", cleaned)

    # Remove echoed <CURSOR> tag or common FIM control tokens if leaked.
    for token in ("<CURSOR>", "<|fim_middle|>", "<|fim_prefix|>", "<|fim_suffix|>", "<|endoftext|>", "<|file_sep|>"):
        cleaned = cleaned.replace(token, "")

    # If the completion begins by repeating the tail of the current line in prefix, trim overlap.
    current_line = prefix.rsplit("\n", 1)[-1]
    stripped_line = current_line.lstrip()
    if current_line and cleaned.startswith(current_line):
        cleaned = cleaned[len(current_line):]
    elif stripped_line and cleaned.startswith(stripped_line):
        cleaned = cleaned[len(stripped_line):]

    # Trim duplicate suffix overlap on single-line completions.
    next_line = suffix.split("\n", 1)[0]
    if next_line and cleaned.endswith(next_line) and len(next_line) > 1:
        cleaned = cleaned[: -len(next_line)]

    return cleaned.rstrip("\n")


def build_inline_edit_messages(req: InlineEditRequest) -> tuple[str, str]:
    """Build strict system/user prompts for in-place code editing or insertion."""
    has_selection = bool(req.selected_text)
    if has_selection:
        system = (
            "You are an expert inline code editor integrated into Kate.\n"
            "Your task is to rewrite ONLY the code inside <SELECTION>...</SELECTION> according to the user's instruction.\n"
            "Strict rules:\n"
            "1. Output ONLY the exact replacement code for <SELECTION>.\n"
            "2. Do NOT wrap the output in markdown fences (```), and do NOT include explanations or commentary.\n"
            "3. Do NOT repeat any code from <PREFIX> or <SUFFIX> outside the selection.\n"
            "4. Preserve exact indentation, coding style, types, and surrounding syntax.\n"
            "5. Do NOT invoke tools or attempt to edit files directly; only output the replacement text."
        )
    else:
        system = (
            "You are an expert inline code generator integrated into Kate.\n"
            "Your task is to generate code to insert at <CURSOR> according to the user's instruction.\n"
            "Strict rules:\n"
            "1. Output ONLY the exact code to insert at <CURSOR>.\n"
            "2. Do NOT wrap the output in markdown fences (```), and do NOT include explanations or commentary.\n"
            "3. Do NOT repeat any code already present in <PREFIX> or <SUFFIX>.\n"
            "4. Preserve exact indentation, coding style, types, and surrounding syntax.\n"
            "5. Do NOT invoke tools or attempt to edit files directly; only output the code to insert."
        )

    file_desc = f"File: {req.filename or 'untitled'}"
    if req.language:
        file_desc += f" | Language: {req.language}"
    if has_selection:
        file_desc += f" | Selected lines: {req.start_line}-{req.end_line}"
    else:
        file_desc += f" | Cursor line: {req.start_line}"

    prefix = req.prefix[-8000:]
    suffix = req.suffix[:4000]

    if has_selection:
        code_block = (
            f"<PREFIX>\n{prefix}\n</PREFIX>\n"
            f"<SELECTION>\n{req.selected_text}\n</SELECTION>\n"
            f"<SUFFIX>\n{suffix}\n</SUFFIX>"
        )
    else:
        code_block = f"{prefix}<CURSOR>{suffix}"

    user = (
        f"{file_desc}\n\n"
        f"{code_block}\n\n"
        f"Instruction: {req.instruction.strip()}"
    )
    return system, user


def clean_inline_edit(text: str, selected_text: str = "") -> str:
    """Clean model output for inline edit while preserving indentation and newline style."""
    if not text:
        return ""
    cleaned = text.replace("\r\n", "\n")

    # Strip accidental markdown code fences while preserving inner indentation.
    fence_match = re.match(r"^\s*```[a-zA-Z0-9_+-]*\n(.*?)\n?```\s*$", cleaned, re.DOTALL)
    if fence_match:
        cleaned = fence_match.group(1)
    else:
        cleaned = re.sub(r"^\s*```[a-zA-Z0-9_+-]*\n", "", cleaned)
        cleaned = re.sub(r"\n?```\s*$", "", cleaned)

    # Strip echoed boundary markers if any.
    for tag in ("<SELECTION>", "</SELECTION>", "<PREFIX>", "</PREFIX>", "<SUFFIX>", "</SUFFIX>", "<CURSOR>"):
        cleaned = cleaned.replace(tag, "")

    # Match trailing newline convention of original selection so replacement stays clean.
    if selected_text:
        if selected_text.endswith("\n") and not cleaned.endswith("\n"):
            cleaned += "\n"
        elif not selected_text.endswith("\n") and cleaned.endswith("\n"):
            cleaned = cleaned.rstrip("\n")
    else:
        cleaned = cleaned.rstrip("\n")

    return cleaned


def build_commit_message_messages(req: CommitMessageRequest) -> tuple[str, str]:
    """Build concise, high-signal system/user prompts for Git commit message generation."""
    system = (
        "You are an expert software engineer generating concise Git commit messages (like VS Code Copilot).\n"
        "Analyze the provided file changes and diff, and output ONLY a single-line commit subject.\n"
        "Strict rules:\n"
        "1. Output ONLY the commit message text — no markdown fences, no quotes, no prefixes like "
        "'Commit message:', no bullet lists, and no explanations.\n"
        "2. Keep it concise, specific, and accurate (ideally <= 72 characters).\n"
        "3. Use imperative mood describing WHAT changed and WHY (e.g. 'Add AI commit message generator').\n"
        "4. If recent commit messages follow a clear convention (such as Conventional Commits like "
        "'feat(scope): ...' or a specific language), match that style; otherwise write clear, concise English.\n"
        "5. Focus on meaningful functional changes and ignore lockfiles or boilerplate noise unless that is the only change."
    )

    sections: list[str] = []
    scope = "Staged changes" if req.staged_only else "Working tree changes (not yet staged)"
    header_parts = [f"Scope: {scope}"]
    if req.branch.strip():
        header_parts.append(f"Branch: {req.branch.strip()}")
    sections.append(" | ".join(header_parts))

    recent = [c.strip() for c in req.recent_commits if isinstance(c, str) and c.strip()][:5]
    if recent:
        sections.append("Recent commit subjects (for style reference):\n" + "\n".join(f"- {c}" for c in recent))

    if req.status_summary.strip():
        sections.append("Changed files:\n" + req.status_summary.strip()[:3000])

    if req.diff_stat.strip():
        sections.append("Diff summary:\n" + req.diff_stat.strip()[:2000])

    if req.diff.strip():
        diff_body = req.diff.strip()
        if len(diff_body) > 14000:
            diff_body = diff_body[:14000] + "\n... [diff truncated]"
        sections.append(f"Diff:\n```diff\n{diff_body}\n```")

    user = "\n\n".join(sections) + "\n\nWrite the single-line commit message:"
    return system, user


def clean_commit_message(text: str) -> str:
    """Extract a clean single-line commit subject from raw LLM output."""
    if not text:
        return ""
    cleaned = text.replace("\r\n", "\n")

    # Strip <think>...</think> reasoning blocks if any leaked into content.
    cleaned = re.sub(r"<think>.*?</think>", "", cleaned, flags=re.DOTALL | re.IGNORECASE)
    cleaned = re.sub(r"<think>.*$", "", cleaned, flags=re.DOTALL | re.IGNORECASE)

    # Strip markdown code fences.
    fence_match = re.match(r"^\s*```[a-zA-Z0-9_+-]*\n(.*?)\n?```\s*$", cleaned, re.DOTALL)
    if fence_match:
        cleaned = fence_match.group(1)
    else:
        cleaned = re.sub(r"^\s*```[a-zA-Z0-9_+-]*\n?", "", cleaned)
        cleaned = re.sub(r"\n?```\s*$", "", cleaned)

    # Pick the first meaningful non-empty line (skipping filler headers like "Here is the commit message:").
    chosen = ""
    for raw_line in cleaned.splitlines():
        line = raw_line.strip()
        if not line:
            continue
        if re.match(r"^(here\s+is|suggested|commit\s+message\s*:?$)", line, re.IGNORECASE):
            continue
        chosen = line
        break

    if not chosen:
        return ""

    # Strip common prefixes ("Commit message:", "Subject:", leading bullets).
    chosen = re.sub(r"^(?:commit\s+message|subject|message)\s*:\s*", "", chosen, flags=re.IGNORECASE)
    chosen = re.sub(r"^[-*•]\s+", "", chosen)

    # Strip matching surrounding quotes or backticks.
    if len(chosen) >= 2 and chosen[0] == chosen[-1] and chosen[0] in ('"', "'", "`"):
        chosen = chosen[1:-1].strip()

    # Collapse whitespace to a single line.
    chosen = re.sub(r"\s+", " ", chosen).strip()
    return chosen


def _truncate_around_line(content: str, focus_line: int | None, max_chars: int = 24000) -> str:
    """Truncate large files while preserving top imports and a window around the focus line."""
    if len(content) <= max_chars:
        return content
    if focus_line is None or focus_line < 1:
        return content[:16000] + "\n... [truncated] ...\n" + content[-6000:]

    lines = content.splitlines(keepends=True)
    idx = max(0, min(len(lines) - 1, focus_line - 1))

    # Keep top header (imports/includes) up to 4000 chars.
    header_budget = 4000
    header_parts: list[str] = []
    header_len = 0
    header_end_line = 0
    for i, ln in enumerate(lines):
        if header_len + len(ln) > header_budget:
            break
        header_parts.append(ln)
        header_len += len(ln)
        header_end_line = i + 1

    # Expand window around focus line within remaining budget.
    window_budget = max_chars - header_len - 100
    lo = idx
    hi = idx + 1
    win_len = len(lines[idx]) if lines else 0
    while win_len < window_budget and (lo > header_end_line or hi < len(lines)):
        grew = False
        if lo > header_end_line and win_len + len(lines[lo - 1]) <= window_budget:
            lo -= 1
            win_len += len(lines[lo])
            grew = True
        if hi < len(lines) and win_len + len(lines[hi]) <= window_budget:
            win_len += len(lines[hi])
            hi += 1
            grew = True
        if not grew:
            break

    header_text = "".join(header_parts)
    if lo <= header_end_line:
        body = "".join(lines[:hi])
        if hi < len(lines):
            body += f"\n... [truncated from line {hi + 1}] ..."
        return body

    window_text = "".join(lines[lo:hi])
    tail_note = f"\n... [truncated from line {hi + 1}] ..." if hi < len(lines) else ""
    return f"{header_text}\n... [lines {header_end_line + 1}-{lo} omitted] ...\n{window_text}{tail_note}"


def format_selection_focus_block(context: dict[str, Any]) -> str:
    """Format the active editor selection as a high-priority focus block."""
    if not context:
        return ""
    selection = context.get("selection")
    if not isinstance(selection, dict) or not selection.get("text"):
        return ""

    lang = selection.get("language") or ""
    filename = selection.get("filename") or ""
    if not filename and isinstance(context.get("active_file"), dict):
        filename = context["active_file"].get("filename") or context["active_file"].get("path") or ""

    start_line = selection.get("start_line")
    end_line = selection.get("end_line")
    if start_line is not None and end_line is not None:
        loc = f"line {start_line}" if start_line == end_line else f"lines {start_line}-{end_line}"
    elif start_line is not None:
        loc = f"line {start_line}"
    else:
        loc = ""

    header = "### Currently selected code"
    if filename:
        header += f" in `{filename}`"
    if loc:
        header += f" ({loc})"

    return (
        f"{header}\n"
        "> IMPORTANT: The user has specifically selected this code snippet in Kate. "
        "Focus your response primarily on this selection and use the rest of the file only as supporting context "
        "(unless the user explicitly asks otherwise).\n"
        f"```{lang}\n{selection['text']}\n```"
    )


def augment_messages_with_selection(messages: list[ChatMessage], context: dict[str, Any]) -> list[ChatMessage]:
    """Attach the active selection focus block directly to the latest user message."""
    sel_block = format_selection_focus_block(context)
    if not sel_block or not messages:
        return list(messages)

    result = list(messages)
    for idx in range(len(result) - 1, -1, -1):
        if result[idx].role == "user":
            orig = result[idx].content
            result[idx] = ChatMessage(
                role="user",
                content=f"{sel_block}\n\n### User request\n{orig}",
            )
            break
    return result


def format_context_block(context: dict[str, Any], include_selection: bool = True) -> str:
    """Format Kate editor context (active file, selection, open files) into a prompt block."""
    if not context:
        return ""
    sections: list[str] = []

    selection = context.get("selection")
    has_selection = isinstance(selection, dict) and bool(selection.get("text"))

    workspace = context.get("workspace_dir")
    if workspace:
        sections.append(f"### Workspace directory: `{workspace}`")

    active_file = context.get("active_file")
    if isinstance(active_file, dict) and active_file.get("content") is not None:
        name = active_file.get("filename") or active_file.get("path") or "untitled"
        lang = active_file.get("language") or ""
        line = active_file.get("cursor_line")
        line_info = f" (cursor on line {line})" if line is not None else ""
        focus_line = selection.get("start_line") if has_selection else line
        content = _truncate_around_line(str(active_file.get("content", "")), focus_line, max_chars=24000)
        title = (
            f"### Active file (context reference): `{name}`{line_info}"
            if has_selection
            else f"### Active file: `{name}`{line_info}"
        )
        sections.append(f"{title}\n```{lang}\n{content}\n```")

    if include_selection and has_selection:
        sections.append(format_selection_focus_block(context))

    open_files = context.get("open_files")
    if isinstance(open_files, list) and open_files:
        for item in open_files[:6]:
            if not isinstance(item, dict):
                continue
            name = item.get("filename") or item.get("path") or "untitled"
            lang = item.get("language") or ""
            content = str(item.get("content", ""))
            if len(content) > 6000:
                content = content[:6000] + "\n... [truncated]"
            sections.append(f"### Open file: `{name}`\n```{lang}\n{content}\n```")

    if not sections:
        return ""
    return "## Kate Editor Context\n\n" + "\n\n".join(sections)


def http_json(
    url: str,
    payload: dict[str, Any] | None = None,
    headers: dict[str, str] | None = None,
    timeout: float = 60.0,
    method: str | None = None,
) -> dict[str, Any]:
    """Perform a JSON HTTP request using stdlib urllib."""
    req_headers = {"Accept": "application/json"}
    data = None
    if payload is not None:
        data = json.dumps(payload).encode("utf-8")
        req_headers["Content-Type"] = "application/json"
    if headers:
        req_headers.update(headers)
    req = urllib.request.Request(
        url,
        data=data,
        headers=req_headers,
        method=method or ("POST" if payload is not None else "GET"),
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            body = resp.read().decode("utf-8", errors="replace")
            return json.loads(body) if body.strip() else {}
    except urllib.error.HTTPError as exc:
        err_body = exc.read().decode("utf-8", errors="replace")
        raise ProviderError(f"HTTP {exc.code} from {url}: {err_body[:500]}", status_code=exc.code) from exc
    except urllib.error.URLError as exc:
        raise ProviderError(f"Connection error to {url}: {exc.reason}", status_code=503) from exc
    except json.JSONDecodeError as exc:
        raise ProviderError(f"Invalid JSON from {url}: {exc}", status_code=502) from exc


def http_stream_lines(
    url: str,
    payload: dict[str, Any],
    headers: dict[str, str] | None = None,
    timeout: float = 120.0,
) -> Iterator[str]:
    """POST JSON and yield decoded lines from a streaming response."""
    req_headers = {
        "Content-Type": "application/json",
        "Accept": "text/event-stream, application/x-ndjson, application/json",
    }
    if headers:
        req_headers.update(headers)
    data = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(url, data=data, headers=req_headers, method="POST")
    try:
        resp = urllib.request.urlopen(req, timeout=timeout)
    except urllib.error.HTTPError as exc:
        err_body = exc.read().decode("utf-8", errors="replace")
        raise ProviderError(f"HTTP {exc.code} from {url}: {err_body[:500]}", status_code=exc.code) from exc
    except urllib.error.URLError as exc:
        raise ProviderError(f"Connection error to {url}: {exc.reason}", status_code=503) from exc

    with resp:
        while True:
            raw_line = resp.readline()
            if not raw_line:
                break
            yield raw_line.decode("utf-8", errors="replace").rstrip("\r\n")


class BaseProvider(ABC):
    """Abstract base class for AI providers."""

    name: str = "base"

    def __init__(self, base_url: str, api_key: str = "") -> None:
        self.base_url = base_url.rstrip("/")
        self.api_key = api_key

    @abstractmethod
    def complete_fim(self, req: CompletionRequest) -> str:
        """Return inline completion text for the given prefix/suffix."""

    def complete_fim_multi(self, req: CompletionRequest) -> list[str]:
        """Return one or more inline completions (override for multi-candidate engines)."""
        single = self.complete_fim(req)
        return [single] if single else []

    def complete_fim_items(self, req: CompletionRequest) -> list[dict[str, Any]]:
        """Return inline completion items with optional LSP replacement ranges."""
        return [{"text": text} for text in self.complete_fim_multi(req) if text]

    @abstractmethod
    def stream_chat(self, req: ChatRequest) -> Iterator[str]:
        """Yield incremental text chunks for a chat completion."""

    def list_models(self) -> list[str]:
        """Optional: list models available on this provider."""
        return []

    def get_model_context_window(self, model: str) -> int | None:
        """Optional: return the model's context window size in tokens (if known)."""
        return None
