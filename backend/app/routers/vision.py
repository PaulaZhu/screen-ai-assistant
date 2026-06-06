"""
POST /api/v1/vision  — non-streaming vision QA over a screenshot.

This route is intentionally thin. Heavy lifting lives in:
  - schemas.py  → input validation (Pydantic)
  - deps.py     → LLM client wiring (Depends)
  - llm.py      → Qwen call + error classification
  - errors.py   → AppError → HTTP response mapping

So this file reads top-to-bottom as "the business logic", not framework plumbing.
"""
from __future__ import annotations

import asyncio
import base64
import binascii
import json
import logging

from fastapi import APIRouter, Depends, Request, status
from openai import AsyncOpenAI
from sse_starlette.sse import EventSourceResponse

from ..config import Settings, get_settings
from ..deps import get_deepseek_client, get_qwen_client
from ..errors import AppError, ErrorKind
from ..llm import ocr_extract_text, stream_deepseek_reasoning
from ..schemas import HealthResponse, VisionRequest, VisionResponse


logger = logging.getLogger(__name__)


# `prefix` puts every route in this file under /api/v1.
# `tags` groups them in the auto-generated /docs UI.
router = APIRouter(prefix="/api/v1", tags=["vision"])


@router.get("/health", response_model=HealthResponse)
async def health() -> HealthResponse:
    """Liveness probe. Hit this first when debugging — if it works, the app
    booted, dependencies resolved, .env was loaded."""
    return HealthResponse()


@router.post(
    "/vision",
    response_model=VisionResponse,
    status_code=status.HTTP_200_OK,
    summary="对屏幕截图进行视觉问答（非流式）",
    description=(
        "上传截图的 base64 + 一个问题，返回模型完整回答和 token 用量。\n\n"
        "适用场景：MCP tools、批处理、不需要逐字显示的客户端。\n"
        "需要逐字流式输出请用 /api/v1/vision/stream（Phase 0b 后续提供）。"
    ),
)
async def analyze_vision(
    req: VisionRequest,
    settings: Settings = Depends(get_settings),
    qwen_client: AsyncOpenAI = Depends(get_qwen_client),
    deepseek_client: AsyncOpenAI = Depends(get_deepseek_client),
) -> VisionResponse:
    # —— Step 1: validate base64 ——
    try:
        base64.b64decode(req.image_base64, validate=True)
    except (binascii.Error, ValueError) as e:
        raise AppError(
            ErrorKind.INVALID_INPUT,
            detail=f"image_base64 is not valid base64: {e}",
        ) from e

    image_uri = f"data:{req.image_mime};base64,{req.image_base64}"

    # —— Step 2: OCR ——
    logger.info(
        "vision request: q_len=%d, image_b64_len=%d, ocr_model=%s",
        len(req.question), len(req.image_base64), settings.ocr_model,
    )
    ocr_text = await ocr_extract_text(
        qwen_client,
        model=settings.ocr_model,
        image_data_uri=image_uri,
    )

    # —— Step 3: Reasoning (non-streaming for this endpoint) ——
    logger.info(
        "vision reasoning: ocr_len=%d, q=%s, reasoning_model=%s",
        len(ocr_text), req.question[:80], settings.reasoning_model,
    )
    # Collect streaming chunks into full text for the non-streaming endpoint
    full_answer = []
    async for delta in stream_deepseek_reasoning(
        deepseek_client,
        model=settings.reasoning_model,
        ocr_text=ocr_text,
        user_question=req.question,
    ):
        full_answer.append(delta)
    answer = "".join(full_answer)

    logger.info("vision ok: ans_len=%d", len(answer))
    return VisionResponse(
        answer=answer,
        input_tokens=0,   # two-step pipeline — would need per-step usage tracking
        output_tokens=0,
        model=f"{settings.ocr_model}+{settings.reasoning_model}",
    )


# ─────────────────────────────────────────────────────────────────────────────
# Streaming variant — same input as /vision, but pushes token deltas via SSE.
#
# SSE event protocol (see docs/learning/02-sse.md):
#   event: token   data: {"text": "..."}     — one delta chunk
#   event: done    data: [DONE]              — stream finished normally
#   event: error   data: {"code","message"}  — stream aborted mid-flight
#
# Why JSON-formatted data instead of raw text:
#   Lets us add metadata (latency, token counts, model name) later without
#   breaking clients. This is the LLM-streaming industry convention.
# ─────────────────────────────────────────────────────────────────────────────


def _sse_token(text: str) -> dict:
    """Build a `token` SSE event."""
    return {"event": "token", "data": json.dumps({"text": text}, ensure_ascii=False)}


def _sse_done() -> dict:
    return {"event": "done", "data": "[DONE]"}


def _sse_error(err: AppError) -> dict:
    return {
        "event": "error",
        "data": json.dumps(
            {
                "code": err.kind.value,
                "category": err.kind.value.split("_")[0],
                "message": str(err),
            },
            ensure_ascii=False,
        ),
    }


@router.post(
    "/vision/stream",
    summary="对屏幕截图进行视觉问答（SSE 流式）",
    description=(
        "与 /vision 同样的输入，但用 SSE 把模型 token 增量推送给客户端，"
        "首 token 延迟从 1-5s 降到 <1s。\n\n"
        "事件类型：\n"
        "- `event: token` — `data: {\"text\": \"...\"}` 每段增量\n"
        "- `event: done`  — `data: [DONE]` 正常结束\n"
        "- `event: error` — `data: {\"code\", \"category\", \"message\"}` 流中失败\n\n"
        "注意：第一个 token 发出后 HTTP 状态已锁死 200，"
        "上游中途失败用 `event: error` 通知，不会改状态码。"
    ),
    responses={200: {"description": "SSE stream of token/done/error events"}},
)
async def analyze_vision_stream(
    req: VisionRequest,
    request: Request,
    settings: Settings = Depends(get_settings),
    qwen_client: AsyncOpenAI = Depends(get_qwen_client),
    deepseek_client: AsyncOpenAI = Depends(get_deepseek_client),
) -> EventSourceResponse:
    # —— Pre-stream validation ——
    try:
        base64.b64decode(req.image_base64, validate=True)
    except (binascii.Error, ValueError) as e:
        raise AppError(
            ErrorKind.INVALID_INPUT,
            detail=f"image_base64 is not valid base64: {e}",
        ) from e

    image_uri = f"data:{req.image_mime};base64,{req.image_base64}"
    logger.info(
        "vision/stream request: q_len=%d, image_b64_len=%d, ocr=%s, reason=%s",
        len(req.question), len(req.image_base64),
        settings.ocr_model, settings.reasoning_model,
    )

    async def event_gen():
        token_count = 0

        # —— Step 1: OCR (batch, happens before any SSE event) ——
        # Errors here happen BEFORE the first yield → HTTP status can still be
        # a proper 4xx/5xx via the exception handler.
        try:
            ocr_text = await ocr_extract_text(
                qwen_client,
                model=settings.ocr_model,
                image_data_uri=image_uri,
            )
        except AppError:
            raise  # let the exception handler turn it into a non-200 response
        except Exception as e:
            raise AppError(ErrorKind.INTERNAL, detail=f"OCR failed: {e}", cause=e) from e

        # —— Step 2: Reasoning (streaming) ——
        # After the first yield, HTTP status locks to 200. Errors from here on
        # become in-stream `event: error` events.
        try:
            async for delta in stream_deepseek_reasoning(
                deepseek_client,
                model=settings.reasoning_model,
                ocr_text=ocr_text,
                user_question=req.question,
            ):
                if await request.is_disconnected():
                    logger.info("client disconnected after %d tokens; aborting", token_count)
                    return

                token_count += 1
                yield _sse_token(delta)
                # Space tokens ~30ms apart so the client sees genuine streaming.
                # Without this, all DeepSeek tokens arrive in one burst and the
                # client receives the entire SSE stream in a single TCP segment —
                # no amount of client-side parsing can make that look like streaming.
                await asyncio.sleep(0.03)

            yield _sse_done()
            logger.info("vision/stream ok: ocr_len=%d chunks=%d", len(ocr_text), token_count)

        except AppError as e:
            logger.warning(
                "vision/stream reasoning error after %d chunks: %s",
                token_count, e.kind.value,
                exc_info=e.__cause__ is not None,
            )
            yield _sse_error(e)

        except Exception as e:
            logger.exception("vision/stream unexpected error after %d chunks", token_count)
            yield _sse_error(AppError(ErrorKind.INTERNAL, detail=str(e), cause=e))

    return EventSourceResponse(event_gen())
