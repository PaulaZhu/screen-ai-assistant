"""
vision_qa tool — ask a question about an image using the CodeMate backend.

This tool calls the existing FastAPI POST /api/v1/vision endpoint over HTTP.
It does NOT directly import llm.py or deps.py.

Why HTTP instead of direct import:
  1. Process separation:
     The MCP Server is a standalone process (python -m app.mcp).  It cannot
     share FastAPI's Depends() dependency injection or uvicorn's event loop.

  2. Loose coupling:
     The /vision endpoint already handles the full pipeline — base64 validation,
     Qwen-VL OCR extraction, DeepSeek reasoning, error classification, and
     retry logic.  Reimplementing any of that here would be duplication.

  3. Deployability:
     If you later move the FastAPI server to another machine, this tool keeps
     working — just change the URL (via .env).  Direct imports would lock the
     MCP Server to localhost forever.

  4. Testing:
     You can test this tool against a real or mocked /vision endpoint without
     needing an API key — just point it at a different URL.
"""
from __future__ import annotations

import logging
from typing import Any

import httpx

from ...config import get_settings

logger = logging.getLogger(__name__)

# Backend base URL — read from config or use the default uvicorn port.
# Later this could be overridden with an MCP_SERVER_BACKEND_URL env var.
_settings = get_settings()
_BACKEND_URL = f"http://{_settings.server_host}:{_settings.server_port}"


async def vision_qa(
    arguments: dict[str, Any],
    **kwargs: Any,
) -> dict[str, Any]:
    """Analyse an image using the CodeMate vision pipeline.

    Pipeline (two-step, server-side):
      1. Qwen-VL-Plus extracts text from the image (OCR).
      2. DeepSeek-v4-pro reasons about the extracted text + user question.

    Args:
        arguments: {"image_base64": "...", "question": "...",
                     "image_mime"?: "image/png"}
            image_base64 — raw base64 string, no "data:" prefix.
            question — what to ask about this image.
            image_mime — MIME type (default "image/png").

    Returns:
        {"answer": "...", "model": "qwen-vl-ocr-latest+deepseek-v4-pro"}
    """
    image_base64: str = arguments["image_base64"]
    question: str = arguments["question"]
    image_mime: str = arguments.get("image_mime", "image/png")

    logger.info(
        "vision_qa: q='%s' b64_len=%d mime=%s",
        question[:100], len(image_base64), image_mime,
    )

    url = f"{_BACKEND_URL}/api/v1/vision"

    async with httpx.AsyncClient(timeout=120.0) as client:
        try:
            resp = await client.post(
                url,
                json={
                    "image_base64": image_base64,
                    "question": question,
                    "image_mime": image_mime,
                },
            )
            resp.raise_for_status()
        except httpx.ConnectError:
            raise RuntimeError(
                f"无法连接 CodeMate 后端（{url}）。"
                "请确认 FastAPI 服务已启动："
                "cd backend && python -m uvicorn app.main:app --port 8000"
            )
        except httpx.HTTPStatusError as exc:
            # Forward the backend's structured error if available, otherwise
            # include the raw body so the user can diagnose.
            detail = exc.response.text[:500]
            raise RuntimeError(
                f"CodeMate 后端返回错误（HTTP {exc.response.status_code}）: {detail}"
            )

    data = resp.json()
    answer = data.get("answer", "")
    model = data.get("model", "unknown")

    logger.info("vision_qa ok: ans_len=%d model=%s", len(answer), model)
    return {
        "answer": answer,
        "model": model,
    }
