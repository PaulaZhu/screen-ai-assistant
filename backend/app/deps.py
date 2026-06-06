"""
Dependency providers for FastAPI Depends().

Each function here is a "factory" that FastAPI calls before invoking a route.
The return value gets injected as the route parameter declared with Depends(get_x).

Why a dedicated module:
  - Routes stay focused on business logic.
  - Tests override these via app.dependency_overrides[get_x] = fake_factory.
  - Phase 1 will add get_db_session(); Phase 3 will add get_current_user(),
    get_agent_context() — they all land here.
"""
from __future__ import annotations

from functools import lru_cache

from fastapi import Depends
from openai import AsyncOpenAI

from .config import Settings, get_settings


@lru_cache(maxsize=1)
def _build_singleton_client(
    api_key: str,
    base_url: str,
    timeout: float,
    max_retries: int,
) -> AsyncOpenAI:
    """Cached AsyncOpenAI construction. One shared httpx pool per provider."""
    return AsyncOpenAI(
        api_key=api_key,
        base_url=base_url,
        timeout=timeout,
        max_retries=max_retries,
    )


def get_qwen_client(settings: Settings = Depends(get_settings)) -> AsyncOpenAI:
    """OCR client — Qwen via DashScope."""
    return _build_singleton_client(
        api_key=settings.dashscope_api_key,
        base_url=settings.dashscope_base_url,
        timeout=settings.llm_timeout_seconds,
        max_retries=settings.llm_max_retries,
    )


def get_deepseek_client(settings: Settings = Depends(get_settings)) -> AsyncOpenAI:
    """Reasoning client — DeepSeek."""
    return _build_singleton_client(
        api_key=settings.deepseek_api_key,
        base_url=settings.deepseek_base_url,
        timeout=settings.llm_timeout_seconds,
        max_retries=settings.llm_max_retries,
    )
