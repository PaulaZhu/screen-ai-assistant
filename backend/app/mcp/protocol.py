"""
JSON-RPC 2.0 message models — Pydantic schemas for the MCP wire format.

MCP uses JSON-RPC 2.0 as its message encoding. There are exactly four message
types (Request, Response, Error, Notification), and the spec is ~5 pages.
Writing these models by hand is ~50 lines; pulling a library would be heavier
than the code it replaces.

Interview readiness: the interviewer can ask "what are the four JSON-RPC
message types" and you answer from memory because you wrote them.
"""
from __future__ import annotations

from typing import Any, Literal

from pydantic import BaseModel, Field


# ── JSON-RPC 2.0 message models ───────────────────────────────────────


class JSONRPCRequest(BaseModel):
    """Client → Server: "please execute <method> with <params>".

    The `id` field pairs this request with its eventual response.  It can be
    an int or a string — both are valid per the spec.  We accept either.
    """

    jsonrpc: Literal["2.0"] = "2.0"
    id: int | str
    method: str
    params: dict[str, Any] | None = None


class JSONRPCNotification(BaseModel):
    """Client → Server: one-way message.  No `id` → no response expected.

    Example: `notifications/initialized` after the initialize handshake.
    """

    jsonrpc: Literal["2.0"] = "2.0"
    method: str
    params: dict[str, Any] | None = None


class JSONRPCResponse(BaseModel):
    """Server → Client: the result of a successful request."""

    jsonrpc: Literal["2.0"] = "2.0"
    id: int | str
    result: Any


class JSONRPCErrorDetail(BaseModel):
    """The `error` object inside an error response (spec §5.1)."""

    code: int
    message: str
    data: Any | None = None


class JSONRPCError(BaseModel):
    """Server → Client: the request failed."""

    jsonrpc: Literal["2.0"] = "2.0"
    id: int | str
    error: JSONRPCErrorDetail


# ── Pre-defined error codes (JSON-RPC 2.0 §5.1) ───────────────────────

PARSE_ERROR = -32700
INVALID_REQUEST = -32600
METHOD_NOT_FOUND = -32601
INVALID_PARAMS = -32602
INTERNAL_ERROR = -32603


# ── Helpers ───────────────────────────────────────────────────────────


def make_error(
    msg_id: int | str, code: int, message: str, data: Any = None
) -> dict[str, Any]:
    """Factory for JSON-RPC error responses.

    Why a plain-dict return instead of JSONRPCError Pydantic model:
      The transport layer serializes with json.dumps(default=str) anyway,
      so going through Pydantic serialisation adds a round-trip with no
      validation benefit.  The error shape is trivial and stable.
    """
    return {
        "jsonrpc": "2.0",
        "id": msg_id,
        "error": {
            "code": code,
            "message": message,
            **({"data": data} if data is not None else {}),
        },
    }
