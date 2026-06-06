"""
Configuration loaded from .env / environment variables.

Why a dedicated module instead of os.environ.get() scattered everywhere:
  - One place defines the contract (what env vars exist, what type, defaults).
  - Pydantic-settings validates on app startup → missing required var = fail fast,
    not "works on my machine, KeyError in prod 3 days later".
  - IDE autocompletes settings.dashscope_api_key but not os.environ.get("DASHSCOPE_API_KEY").
"""
from functools import lru_cache
from pathlib import Path

from pydantic import Field
from pydantic_settings import BaseSettings, SettingsConfigDict


# Project root is two levels up from this file: backend/app/config.py → repo root.
PROJECT_ROOT = Path(__file__).resolve().parent.parent.parent


class Settings(BaseSettings):
    """All runtime config. Loaded from .env at startup."""

    # —— OCR model (Qwen-VL via Aliyun DashScope, OpenAI-compatible endpoint) ——
    dashscope_api_key: str = Field(..., description="DashScope API key; required")
    dashscope_base_url: str = Field(
        default="https://dashscope.aliyuncs.com/compatible-mode/v1",
        description="Qwen OpenAI-compatible endpoint",
    )
    ocr_model: str = Field(default="qwen-vl-ocr-latest")

    # —— Reasoning model (DeepSeek, OpenAI-compatible endpoint) ——
    deepseek_api_key: str = Field(..., description="DeepSeek API key; required")
    deepseek_base_url: str = Field(
        default="https://api.deepseek.com",
        description="DeepSeek OpenAI-compatible endpoint",
    )
    reasoning_model: str = Field(default="deepseek-v4-pro")

    # —— LLM call tuning (shared) ——
    llm_timeout_seconds: float = Field(default=60.0)
    llm_max_retries: int = Field(default=2)

    # —— Server ——
    server_host: str = Field(default="127.0.0.1")
    server_port: int = Field(default=8000)
    log_level: str = Field(default="INFO")

    model_config = SettingsConfigDict(
        env_file=PROJECT_ROOT / ".env",
        env_file_encoding="utf-8",
        case_sensitive=False,
        extra="ignore",
    )


@lru_cache(maxsize=1)
def get_settings() -> Settings:
    """Return a process-wide singleton Settings.

    Why @lru_cache: we want to parse .env exactly once. FastAPI will call
    get_settings() as a Depends() many times per request; this makes it free.

    For tests: call get_settings.cache_clear() to force a re-read, or use
    FastAPI's dependency_overrides to inject a fake.
    """
    return Settings()
