"""
CodeMate backend entrypoint.

Run locally:
    cd backend
    ../.venv/Scripts/python.exe -m uvicorn app.main:app --reload --port 8000

What this file does:
  1. Construct the FastAPI app.
  2. Configure logging.
  3. Mount routers.
  4. Wire exception handlers.

That's all. Business logic does NOT live here — it lives in routers/* and llm.py.
"""
from __future__ import annotations

import logging

from fastapi import FastAPI

from .config import get_settings
from .errors import register_exception_handlers
from .routers import vision


def _configure_logging(level: str) -> None:
    """Single logging config call. Without basicConfig, logger.info() in our
    modules would emit nothing — that's a confusing newbie trap."""
    logging.basicConfig(
        level=level.upper(),
        format="%(asctime)s %(levelname)s [%(name)s] %(message)s",
        datefmt="%Y-%m-%d %H:%M:%S",
    )


def create_app() -> FastAPI:
    """Application factory.

    Why a factory instead of `app = FastAPI(); ...` at module top level:
      - Tests can build a fresh app per test.
      - Different deployments (prod / staging) can pass different settings.
      - Avoids "import this module = side effect of building everything" — keeps
        imports cheap and predictable.
    """
    settings = get_settings()
    _configure_logging(settings.log_level)

    app = FastAPI(
        title="CodeMate Backend",
        version="0.1.0",
        description=(
            "Screen-aware AI coding agent backend. Phase 0b: vision QA only. "
            "See ROADMAP.md for the full plan."
        ),
    )

    # Routes.
    app.include_router(vision.router)

    # Exception handlers — must be registered AFTER the app is built but
    # BEFORE the first request arrives. Doing it here is the conventional spot.
    register_exception_handlers(app)

    return app


# Module-level `app` is what `uvicorn app.main:app` looks for by name.
app = create_app()
