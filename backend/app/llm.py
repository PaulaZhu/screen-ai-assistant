"""
LLM client wrappers: Qwen (OCR) + DeepSeek (reasoning).

The ONLY module that knows about OpenAI SDK specifics. Routes call
ocr_extract_text() + stream_deepseek_reasoning() and get back text or
async-iterated chunks; they never touch openai or httpx directly.

Pipeline (two-step):
  1. OCR:  image → Qwen qwen-vl-ocr-latest → extracted text
  2. Chat: extracted text + user question → DeepSeek → streaming answer

Why two models:
  - OCR model specializes in vision → text extraction
  - Reasoning model specializes in understanding + answering
  - Both are OpenAI-compatible, so we reuse the same SDK
"""
from __future__ import annotations

import logging
from typing import AsyncIterator

from openai import (
    APIConnectionError,
    APIStatusError,
    APITimeoutError,
    AsyncOpenAI,
    AuthenticationError,
    RateLimitError,
)

from .errors import AppError, ErrorKind

logger = logging.getLogger(__name__)


# ────────────────────────────────────────────────────────────────────
# OCR Step: Qwen VL → extracted text (non-streaming)
# ────────────────────────────────────────────────────────────────────

async def ocr_extract_text(
    client: AsyncOpenAI,
    *,
    model: str,
    image_data_uri: str,
) -> str:
    """Send an image to the OCR model, get back extracted text.

    Non-streaming — OCR is a batch step; we need the full text before
    we can pass it to the reasoning model.
    """
    messages = [
        {
            "role": "user",
            "content": [
                {
                    "type": "image_url",
                    "image_url": {"url": image_data_uri},
                },
                {
                    "type": "text",
                    "text": (
                        "请提取这张截图中的所有文字内容。"
                        "保持原有格式（段落、换行、缩进）。"
                        "不要添加任何解释或注释，只返回提取的文字。"
                    ),
                },
            ],
        }
    ]

    try:
        resp = await client.chat.completions.create(
            model=model,
            messages=messages,
            temperature=0,
            stream=False,
        )
    except AuthenticationError as e:
        raise AppError(ErrorKind.UPSTREAM_AUTH, detail=f"OCR auth: {e}", cause=e) from e
    except RateLimitError as e:
        raise AppError(ErrorKind.UPSTREAM_RATE_LIMIT, detail=f"OCR rate limit: {e}", cause=e) from e
    except APITimeoutError as e:
        raise AppError(ErrorKind.UPSTREAM_TIMEOUT, detail=f"OCR timeout: {e}", cause=e) from e
    except APIConnectionError as e:
        raise AppError(ErrorKind.UPSTREAM_UNREACHABLE, detail=f"OCR network: {e}", cause=e) from e
    except APIStatusError as e:
        raise AppError(
            ErrorKind.UPSTREAM_ERROR,
            detail=f"OCR status={e.status_code}: {e}",
            cause=e,
        ) from e

    text = resp.choices[0].message.content or ""
    logger.info(
        "OCR done: model=%s in_tok=%d out_tok=%d text_len=%d",
        model,
        resp.usage.prompt_tokens if resp.usage else 0,
        resp.usage.completion_tokens if resp.usage else 0,
        len(text),
    )
    return text


# ────────────────────────────────────────────────────────────────────
# Reasoning Step: DeepSeek → streaming answer
# ────────────────────────────────────────────────────────────────────

_SYSTEM_PROMPT = (
    "You are a helpful screen-reading assistant. The user has taken a screenshot "
    "and the OCR system has extracted the text content from it. "
    "Your job is to answer the user's question based on the extracted screen text. "
    "Be concise and direct. If the extracted text doesn't contain the answer, "
    "say so honestly. Respond in the same language as the user's question."
)


async def stream_deepseek_reasoning(
    client: AsyncOpenAI,
    *,
    model: str,
    ocr_text: str,
    user_question: str,
) -> AsyncIterator[str]:
    """Stream DeepSeek's answer. Yields delta text chunks.

    The OCR text is passed as the first user message (with the extracted content),
    followed by the user's actual question as a second user message.
    This gives DeepSeek clear separation between context and query.
    """
    messages = [
        {"role": "system", "content": _SYSTEM_PROMPT},
        {
            "role": "user",
            "content": f"Here is the text extracted from the screenshot:\n\n```\n{ocr_text}\n```",
        },
        {"role": "user", "content": user_question},
    ]

    try:
        stream = await client.chat.completions.create(
            model=model,
            messages=messages,
            temperature=0,
            stream=True,
        )
        async for chunk in stream:
            if not chunk.choices:
                continue
            delta = chunk.choices[0].delta.content
            if delta:
                yield delta
    except AuthenticationError as e:
        raise AppError(ErrorKind.UPSTREAM_AUTH, detail=f"DeepSeek auth: {e}", cause=e) from e
    except RateLimitError as e:
        raise AppError(ErrorKind.UPSTREAM_RATE_LIMIT, detail=f"DeepSeek rate limit: {e}", cause=e) from e
    except APITimeoutError as e:
        raise AppError(ErrorKind.UPSTREAM_TIMEOUT, detail=f"DeepSeek timeout: {e}", cause=e) from e
    except APIConnectionError as e:
        raise AppError(ErrorKind.UPSTREAM_UNREACHABLE, detail=f"DeepSeek network: {e}", cause=e) from e
    except APIStatusError as e:
        raise AppError(
            ErrorKind.UPSTREAM_ERROR,
            detail=f"DeepSeek status={e.status_code}: {e}",
            cause=e,
        ) from e
