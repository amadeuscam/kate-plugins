"""Workspace-sandboxed file tools for Agent mode on OpenAI-compatible providers."""

from __future__ import annotations

from pathlib import Path
from typing import Any

SKIP_DIRS = {
    ".git",
    ".venv",
    "venv",
    "__pycache__",
    "node_modules",
    ".ruff_cache",
    ".pytest_cache",
    ".mypy_cache",
    "build",
    "dist",
    "target",
}

AGENT_TOOLS_OPENAI: list[dict[str, Any]] = [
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
    {
        "type": "function",
        "function": {
            "name": "read_file",
            "description": "Read a file inside the workspace to inspect its contents before editing.",
            "parameters": {
                "type": "object",
                "properties": {
                    "path": {
                        "type": "string",
                        "description": "Path to the file (relative to workspace root or absolute inside workspace).",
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
            "name": "list_files",
            "description": "List files inside the workspace or a subdirectory.",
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


def resolve_workspace_path(
    workspace_dir: str,
    raw_path: str,
    active_file_path: str = "",
) -> Path:
    """Resolve `raw_path` strictly inside `workspace_dir`, preventing path traversal."""
    ws = Path(workspace_dir).resolve()
    cleaned = (raw_path or "").strip()
    if not cleaned:
        raise ValueError("path is required")

    # If the model passed only the basename of the active file, map directly to the active file.
    if active_file_path:
        af = Path(active_file_path).resolve()
        if cleaned == af.name or cleaned == str(af):
            try:
                af.relative_to(ws)
                return af
            except ValueError:
                pass

    p = Path(cleaned)
    candidate = p.resolve() if p.is_absolute() else (ws / p).resolve()
    try:
        candidate.relative_to(ws)
    except ValueError as exc:
        raise ValueError(f"Path outside workspace: {raw_path}") from exc
    return candidate


def _display_rel(ws: Path, target: Path) -> str:
    try:
        return str(target.relative_to(ws))
    except ValueError:
        return target.name


def execute_agent_tool(
    name: str,
    args: dict[str, Any],
    workspace_dir: str,
    active_file_path: str = "",
) -> tuple[dict[str, Any], str]:
    """Execute an agent tool inside `workspace_dir`.

    Returns `(json_result_for_llm, markdown_status_note_for_ui)`.
    """
    ws = Path(workspace_dir).resolve()

    try:
        if name == "edit_file":
            target = resolve_workspace_path(workspace_dir, str(args.get("path", "")), active_file_path)
            if not target.is_file():
                return {"ok": False, "error": f"File not found: {target.name}"}, f"> **Error al editar:** no existe `{target.name}`"
            old_text = str(args.get("old_text", ""))
            new_text = str(args.get("new_text", ""))
            if not old_text:
                return {"ok": False, "error": "old_text must be non-empty"}, "> **Error al editar:** `old_text` vacío"
            original = target.read_text(encoding="utf-8")
            count = original.count(old_text)
            if count == 0:
                return (
                    {"ok": False, "error": "old_text not found verbatim in file; call read_file to check exact text."},
                    f"> **Aviso:** no se encontró el bloque exacto en `{_display_rel(ws, target)}`",
                )
            updated = original.replace(old_text, new_text, 1)
            target.write_text(updated, encoding="utf-8")
            rel = _display_rel(ws, target)
            return (
                {"ok": True, "path": rel, "replacements": 1},
                f"> **Editado:** `{rel}`",
            )

        if name == "write_file":
            target = resolve_workspace_path(workspace_dir, str(args.get("path", "")), active_file_path)
            content = str(args.get("content", ""))
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(content, encoding="utf-8")
            rel = _display_rel(ws, target)
            return (
                {"ok": True, "path": rel, "bytes": len(content.encode("utf-8"))},
                f"> **Guardado:** `{rel}`",
            )

        if name == "read_file":
            target = resolve_workspace_path(workspace_dir, str(args.get("path", "")), active_file_path)
            if not target.is_file():
                return {"ok": False, "error": f"File not found: {target.name}"}, f"> **No encontrado:** `{target.name}`"
            lines = target.read_text(encoding="utf-8", errors="replace").splitlines()
            start = max(1, int(args.get("start_line") or 1))
            end = min(len(lines), int(args.get("end_line") or 300))
            snippet = "\n".join(lines[start - 1 : end])[:32000]
            rel = _display_rel(ws, target)
            return (
                {"ok": True, "path": rel, "total_lines": len(lines), "start_line": start, "end_line": end, "content": snippet},
                f"> **Leído:** `{rel}` (L{start}–L{end})",
            )

        if name == "list_files":
            subdir = str(args.get("subdir") or "").strip()
            base = resolve_workspace_path(workspace_dir, subdir, "") if subdir else ws
            if not base.is_dir():
                return {"ok": False, "error": f"Directory not found: {subdir}"}, ""
            found: list[str] = []
            for item in sorted(base.rglob("*")):
                if any(part in SKIP_DIRS for part in item.relative_to(ws).parts):
                    continue
                if item.is_file():
                    found.append(_display_rel(ws, item))
                    if len(found) >= 120:
                        break
            return (
                {"ok": True, "files": found, "truncated": len(found) >= 120},
                f"> **Explorados:** {len(found)} archivos en `{subdir or '.'}`",
            )

        return {"ok": False, "error": f"Unknown tool: {name}"}, f"> **Herramienta desconocida:** `{name}`"
    except Exception as exc:  # noqa: BLE001
        return {"ok": False, "error": str(exc)}, f"> **Error ({name}):** {exc}"


def build_agent_system_instructions(workspace_dir: str, active_file_path: str = "") -> str:
    """Return system prompt instructions enabling direct workspace editing via tools."""
    ws = Path(workspace_dir).resolve()
    active_hint = ""
    if active_file_path:
        try:
            rel = str(Path(active_file_path).resolve().relative_to(ws))
        except ValueError:
            rel = active_file_path
        active_hint = f"\n- Archivo activo actual: `{rel}` (usa esta ruta al llamar a `edit_file` o `read_file`)."
    return (
        "MODO AGENTE ACTIVO (edición directa de archivos):\n"
        f"- Directorio del proyecto: `{ws}`.{active_hint}\n"
        "- Tienes herramientas reales para modificar archivos (`edit_file`, `write_file`, `read_file`, `list_files`).\n"
        "- Cuando el usuario te pida cambiar, corregir o crear código en un archivo, USA `edit_file` o `write_file` "
        "directamente sobre el archivo (no digas que no tienes herramientas). Tras aplicar el cambio, responde brevemente confirmando qué cambiaste."
    )
