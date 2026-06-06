"""
Error classification → HTTP responses.

Solves the long-standing pain point: "the request failed, but I can't tell
if it's the network, the API key, or the model generation".

Strategy:
  - Each call site raises an UpstreamError(kind=...) with a specific kind.
  - A FastAPI exception handler maps every kind to (status_code, error code, message).
  - Client gets a uniform JSON body: {"error": {"code", "category", "message"}}.
  - Logs the FULL exception server-side; clients see a sanitized message.

Status code conventions used here:
  401  → upstream rejected our API key  (key problem)
  408  → request timed out before upstream responded  (rarely used)
  413  → request body too large
  422  → input validation failed (FastAPI/Pydantic default — we don't override)
  429  → upstream rate limited us  (rate-limit problem)
  502  → upstream returned an error  (provider down or bad gateway)
  504  → upstream call timed out  (network or provider slowness)
"""
from __future__ import annotations

import logging
from enum import Enum
from typing import Any

from fastapi import FastAPI, Request
from fastapi.responses import JSONResponse


logger = logging.getLogger(__name__)


class ErrorKind(str, Enum):
    """Coarse-grained classification. Add cases as new failure modes appear."""

    # Client-side input problems
    INVALID_INPUT = "invalid_input"
    PAYLOAD_TOO_LARGE = "payload_too_large"

    # Upstream LLM provider problems — the user's #1 pain point lives here.
    UPSTREAM_AUTH = "upstream_auth"          # 401/403 from Qwen
    UPSTREAM_RATE_LIMIT = "upstream_rate"    # 429 from Qwen
    UPSTREAM_TIMEOUT = "upstream_timeout"    # we waited too long
    UPSTREAM_ERROR = "upstream_error"        # everything else from Qwen (5xx, malformed)
    UPSTREAM_UNREACHABLE = "upstream_net"    # network never connected

    # Our own bugs
    INTERNAL = "internal"


# Mapping ErrorKind → HTTP status code. Centralized so we can audit it in one read.
_KIND_TO_STATUS: dict[ErrorKind, int] = {
    ErrorKind.INVALID_INPUT: 400,
    ErrorKind.PAYLOAD_TOO_LARGE: 413,
    ErrorKind.UPSTREAM_AUTH: 401,
    ErrorKind.UPSTREAM_RATE_LIMIT: 429,
    ErrorKind.UPSTREAM_TIMEOUT: 504,
    ErrorKind.UPSTREAM_ERROR: 502,
    ErrorKind.UPSTREAM_UNREACHABLE: 502,
    ErrorKind.INTERNAL: 500,
}

# Human-readable default messages. The original exception details are logged
# server-side; clients see this clean message.
_KIND_TO_MESSAGE: dict[ErrorKind, str] = {
    ErrorKind.INVALID_INPUT: "请求参数无效",
    ErrorKind.PAYLOAD_TOO_LARGE: "请求体过大",
    ErrorKind.UPSTREAM_AUTH: "上游服务鉴权失败，请检查 API key",
    ErrorKind.UPSTREAM_RATE_LIMIT: "上游服务限流，请稍后重试",
    ErrorKind.UPSTREAM_TIMEOUT: "上游服务响应超时",
    ErrorKind.UPSTREAM_ERROR: "上游服务返回错误",
    ErrorKind.UPSTREAM_UNREACHABLE: "无法连接上游服务，请检查网络",
    ErrorKind.INTERNAL: "服务内部错误",
}


class AppError(Exception):
    """Domain exception. Raise this anywhere; the handler turns it into a response.

    Why a custom exception class instead of raising HTTPException everywhere:
      - Keeps the *kind* (a semantic concept) decoupled from the *HTTP code*
        (a transport detail). If we later expose this app over gRPC or MCP,
        we still have a clean kind enum to translate from.
      - Centralizes status/message decisions in this module, not at call sites.
    """

    def __init__(
        self,
        kind: ErrorKind,
        *,
        detail: str | None = None,
        cause: Exception | None = None,
    ) -> None:
        self.kind = kind
        self.detail = detail            # extra context for logs (not exposed to client by default)
        self.__cause__ = cause          # preserves the original traceback for logging
        super().__init__(detail or _KIND_TO_MESSAGE[kind])


def _build_response_body(kind: ErrorKind, message: str) -> dict[str, Any]:
    return {
        "error": {
            "code": kind.value,                  # stable machine-readable code, e.g. "upstream_auth"
            "category": kind.value.split("_")[0],  # coarse bucket: invalid / upstream / internal
            "message": message,                   # human-readable, may be localized later
        }
    }


def register_exception_handlers(app: FastAPI) -> None:
    """Wire AppError → JSON response on the FastAPI app."""

    @app.exception_handler(AppError)
    async def handle_app_error(request: Request, exc: AppError) -> JSONResponse:
        status = _KIND_TO_STATUS[exc.kind]
        # Log full context server-side. exc_info=True attaches the traceback.
        logger.warning(
            "AppError %s on %s %s: %s",
            exc.kind.value,
            request.method,
            request.url.path,
            exc.detail or "(no detail)",
            exc_info=exc.__cause__ is not None,
        )
        message = _KIND_TO_MESSAGE[exc.kind]
        return JSONResponse(status_code=status, content=_build_response_body(exc.kind, message))

    # Catch-all for unexpected exceptions. Without this, FastAPI returns a generic
    # 500 with no body — clients can't tell anything. With this, they always get
    # the structured error shape, even on unexpected crashes.
    @app.exception_handler(Exception)
    async def handle_unexpected(request: Request, exc: Exception) -> JSONResponse:
        logger.exception(
            "Unhandled exception on %s %s",
            request.method,
            request.url.path,
        )
        return JSONResponse(
            status_code=500,
            content=_build_response_body(ErrorKind.INTERNAL, _KIND_TO_MESSAGE[ErrorKind.INTERNAL]),
        )
