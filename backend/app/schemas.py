"""
Pydantic schemas for HTTP request/response bodies.

These are the EXTERNAL contract — what clients see. Renaming/removing a field
here is a breaking change. Internal value objects (e.g. llm.VisionResult) live
elsewhere precisely so we can evolve internals without breaking the API.

All field constraints (min_length, max_length) live here, not in routers,
so FastAPI rejects bad inputs BEFORE the route function even runs (HTTP 422
with a precise per-field error report — for free).
"""
from __future__ import annotations

from pydantic import BaseModel, Field


# Reasonable cap. A 1080p PNG screenshot base64-encoded is ~3 MB; 10 MB lets
# users send 4K screens with headroom. Beyond that we'd want chunked upload.
MAX_IMAGE_BASE64_CHARS = 10 * 1024 * 1024


class VisionRequest(BaseModel):
    """POST /api/v1/vision body."""

    image_base64: str = Field(
        ...,
        description="截图的 base64 编码（不含 data: 前缀）。后端会自动加上 data URI 头。",
        min_length=100,                                  # smaller than this can't be a real image
        max_length=MAX_IMAGE_BASE64_CHARS,
    )
    question: str = Field(
        ...,
        description="对这张截图想问的问题",
        min_length=1,
        max_length=2000,
    )
    image_mime: str = Field(
        default="image/png",
        description="图片 MIME 类型；Qwen-VL 支持 png/jpeg/webp",
        pattern=r"^image/(png|jpe?g|webp)$",            # validated at request time
    )


class VisionResponse(BaseModel):
    """POST /api/v1/vision response (non-streaming)."""

    answer: str = Field(..., description="模型对图片+问题的完整回答")
    input_tokens: int = Field(..., description="输入消耗的 token（图片+提示词）")
    output_tokens: int = Field(..., description="输出消耗的 token")
    model: str = Field(..., description="实际使用的模型名")


class HealthResponse(BaseModel):
    """GET /api/v1/health response. Minimal liveness probe."""

    status: str = Field(default="ok")
    service: str = Field(default="codemate-backend")
