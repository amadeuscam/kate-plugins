"""Configuration management for Kate Copilot backend."""

from __future__ import annotations

import copy
import json
import os
from pathlib import Path
from typing import Any

CONFIG_DIR = Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config")) / "kate-copilot"
CONFIG_FILE = CONFIG_DIR / "config.json"

DEFAULT_CONFIG: dict[str, Any] = {
    "server": {
        "host": "127.0.0.1",
        "port": 17432,
        "auto_start": True,
    },
    "completion": {
        "enabled": True,
        "provider": "ollama",
        "model": "qwen2.5-coder:1.5b",
        "debounce_ms": 450,
        "max_tokens": 128,
        "temperature": 0.1,
    },
    "chat": {
        "provider": "ollama",
        "model": "qwen2.5-coder:7b",
        "temperature": 0.3,
        "max_tokens": 0,
        "reasoning_effort": "",
        "system_prompt": (
            "You are Kate Copilot, an expert programming assistant integrated into the Kate editor. "
            "Respond clearly and concisely. When suggesting code, use Markdown code blocks with the language specified."
        ),
    },
    "providers": {
        "ollama": {
            "base_url": "http://127.0.0.1:11434",
            "api_key": "",
            "default_completion_model": "qwen2.5-coder:1.5b",
            "default_chat_model": "qwen2.5-coder:7b",
        },
        "openai": {
            "base_url": "https://api.openai.com/v1",
            "api_key": "",
            "default_completion_model": "gpt-4o-mini",
            "default_chat_model": "gpt-4o",
        },
        "gemini": {
            "base_url": "https://generativelanguage.googleapis.com/v1beta",
            "api_key": "",
            "default_completion_model": "gemini-2.5-flash",
            "default_chat_model": "gemini-2.5-pro",
        },
        "anthropic": {
            "base_url": "https://api.anthropic.com/v1",
            "api_key": "",
            "default_completion_model": "claude-haiku-4-5",
            "default_chat_model": "claude-sonnet-4-5",
        },
        "github-copilot": {
            "base_url": "",
            "api_key": "",
            "default_completion_model": "copilot-lsp",
            "default_chat_model": "auto",
        },
    },
}

ENV_API_KEY_MAP = {
    "openai": ["OPENAI_API_KEY"],
    "gemini": ["GEMINI_API_KEY", "GOOGLE_API_KEY"],
    "anthropic": ["ANTHROPIC_API_KEY"],
    "ollama": ["OLLAMA_API_KEY"],
}


def deep_merge(base: dict[str, Any], override: dict[str, Any]) -> dict[str, Any]:
    """Recursively merge override into a copy of base."""
    result = copy.deepcopy(base)
    for key, value in override.items():
        if isinstance(value, dict) and isinstance(result.get(key), dict):
            result[key] = deep_merge(result[key], value)
        else:
            result[key] = copy.deepcopy(value)
    return result


def load_config(config_path: Path | None = None) -> dict[str, Any]:
    """Load config from disk merged with defaults."""
    path = config_path or CONFIG_FILE
    if not path.exists():
        return copy.deepcopy(DEFAULT_CONFIG)
    try:
        with path.open("r", encoding="utf-8") as fh:
            data = json.load(fh)
        if not isinstance(data, dict):
            return copy.deepcopy(DEFAULT_CONFIG)
        return deep_merge(DEFAULT_CONFIG, data)
    except (OSError, json.JSONDecodeError):
        return copy.deepcopy(DEFAULT_CONFIG)


def save_config(config: dict[str, Any], config_path: Path | None = None) -> dict[str, Any]:
    """Merge config with defaults and write atomically with 0600 permissions."""
    path = config_path or CONFIG_FILE
    merged = deep_merge(DEFAULT_CONFIG, config)
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = path.with_suffix(".json.tmp")
    with tmp_path.open("w", encoding="utf-8") as fh:
        json.dump(merged, fh, indent=2, ensure_ascii=False)
        fh.write("\n")
    try:
        os.chmod(tmp_path, 0o600)
    except OSError:
        pass
    tmp_path.replace(path)
    return merged


def resolve_api_key(provider_name: str, provider_cfg: dict[str, Any]) -> str:
    """Return configured API key or fall back to environment variables."""
    key = (provider_cfg.get("api_key") or "").strip()
    if key:
        return key
    for env_var in ENV_API_KEY_MAP.get(provider_name, []):
        env_val = os.environ.get(env_var, "").strip()
        if env_val:
            return env_val
    return ""


def resolve_base_url(provider_name: str, provider_cfg: dict[str, Any]) -> str:
    """Return configured base URL or fall back to environment/defaults."""
    url = (provider_cfg.get("base_url") or "").strip()
    if provider_name == "ollama" and not url:
        url = os.environ.get("OLLAMA_HOST", "http://127.0.0.1:11434").strip()
    if not url:
        url = DEFAULT_CONFIG["providers"].get(provider_name, {}).get("base_url", "")
    return url.rstrip("/")
