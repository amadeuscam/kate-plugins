"""Provider factory for Kate Copilot."""

from __future__ import annotations

from typing import Any

from config import resolve_api_key, resolve_base_url
from providers.anthropic import AnthropicProvider
from providers.base import BaseProvider, ProviderError
from providers.gemini import GeminiProvider
from providers.github_copilot import GitHubCopilotProvider
from providers.ollama import OllamaProvider
from providers.openai_compat import OpenAICompatProvider

PROVIDER_CLASSES: dict[str, type[BaseProvider]] = {
    "ollama": OllamaProvider,
    "openai": OpenAICompatProvider,
    "gemini": GeminiProvider,
    "anthropic": AnthropicProvider,
    "github-copilot": GitHubCopilotProvider,
}


def create_provider(provider_name: str, config: dict[str, Any]) -> BaseProvider:
    """Instantiate a provider by name from the active configuration."""
    name = (provider_name or "ollama").strip().lower()
    cls = PROVIDER_CLASSES.get(name)
    if cls is None:
        raise ProviderError(f"Proveedor desconocido: {provider_name}", status_code=400)
    provider_cfg = (config.get("providers") or {}).get(name) or {}
    base_url = resolve_base_url(name, provider_cfg)
    api_key = resolve_api_key(name, provider_cfg)
    return cls(base_url=base_url, api_key=api_key)
