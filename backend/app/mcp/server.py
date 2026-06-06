"""
MCP Server — JSON-RPC main loop + MCP protocol method handlers.

Architecture (layered, bottom-up):
  StdioTransport  — reads/writes line-delimited JSON over stdin/stdout.
  protocol.py     — JSON-RPC 2.0 message shapes + error factory.
  tool_schemas.py — JSON Schema definitions for every registered tool.
  tools/*.py      — actual tool implementations (async, framework-free).
  server.py       — this file: wires everything together.

The MCPServer class owns:
  - A StdioTransport (swappable for tests).
  - A MemoryStore instance shared across all tool calls.
  - A dispatch table mapping MCP method names → handler methods.

Design notes:
  - The main loop is synchronous (blocking stdin.readline).  Tool handlers
    are async (httpx, asyncio).  We bridge the two with asyncio.run().
    This is intentional: stdio has no event loop to integrate with, and
    creating a new event loop per tool call is cheap (< 0.5ms).
  - All handlers return plain dicts.  The main loop wraps them into the
    JSON-RPC response envelope.  Handlers never see JSON-RPC internals.
  - Notifications (no `id` field) are handled but not responded to.
"""
from __future__ import annotations

import asyncio
import json
import logging
import traceback
from typing import Any

from .protocol import (
    INTERNAL_ERROR,
    METHOD_NOT_FOUND,
    make_error,
)
from .transport import StdioTransport
from .memory_store import MemoryStore
from .tool_schemas import ALL_TOOL_SCHEMAS
from .tools import TOOL_HANDLERS

logger = logging.getLogger(__name__)

# Server identity — returned in the initialize response so the client knows
# who it's talking to.
SERVER_NAME = "codemate-mcp"
SERVER_VERSION = "0.1.0"

# MCP protocol version we implement.
PROTOCOL_VERSION = "2024-11-05"


class MCPServer:
    """MCP protocol server over stdio transport.

    Usage:
        server = MCPServer()
        server.run()   # blocks until stdin closes (client disconnects)

    For tests, inject a fake transport:
        server = MCPServer(transport=FakeTransport())
        server.run()
    """

    def __init__(self, transport: StdioTransport | None = None) -> None:
        self.transport = transport or StdioTransport()
        self.memory_store = MemoryStore()

    # ── Main loop ─────────────────────────────────────────────────────

    def run(self) -> None:
        """Blocking main loop.  Reads stdin line-by-line until EOF.

        Each line is one JSON-RPC message.  The loop is intentionally
        synchronous — stdin.readline() is a blocking OS call with nothing
        to await.  Tool handlers that do async work (HTTP calls to the
        vision backend) get their own mini event loop via asyncio.run().
        """
        logger.info(
            "CodeMate MCP Server v%s started (stdio, protocol %s)",
            SERVER_VERSION, PROTOCOL_VERSION,
        )

        while True:
            raw = self.transport.read_message()
            if raw is None:
                logger.info("stdin closed — shutting down")
                break

            self._dispatch(raw)

    # ── Message dispatch ──────────────────────────────────────────────

    def _dispatch(self, raw: dict[str, Any]) -> None:
        """Route one incoming message to its handler.

        Dispatch rules:
          - Message has `method` + `id`     → Request:  handle + respond.
          - Message has `method`, no `id`    → Notification: handle, no response.
          - Message has `id`, no `method`    → Malformed: error response.
          - Unknown `method`                 → METHOD_NOT_FOUND error.
          - Handler raises                   → INTERNAL_ERROR with the message.
        """
        msg_id = raw.get("id")
        method = raw.get("method")
        params = raw.get("params") or {}

        # ── method-less message: malformed ──
        if method is None:
            if msg_id is not None:
                self._respond_error(
                    msg_id,
                    -32600,
                    "Invalid Request: missing 'method' field",
                )
            return

        # ── find handler ──
        handler = self._dispatch_table.get(method)
        if handler is None:
            logger.warning("unknown method: %s", method)
            if msg_id is not None:
                self._respond_error(
                    msg_id,
                    METHOD_NOT_FOUND,
                    f"Method not found: {method}",
                )
            return

        # ── execute ──
        try:
            result = handler(params)
        except Exception as exc:
            logger.error(
                "handler '%s' failed: %s\n%s",
                method, exc, traceback.format_exc(),
            )
            if msg_id is not None:
                self._respond_error(
                    msg_id,
                    INTERNAL_ERROR,
                    str(exc),
                )
            return

        # ── respond (if it's a Request, not a Notification) ──
        if msg_id is not None:
            self._respond_ok(msg_id, result)

    # ── MCP protocol handlers ─────────────────────────────────────────

    @property
    def _dispatch_table(self) -> dict[str, Any]:
        """Lazy-built dispatch table.

        We use a property so subclasses can override individual handlers
        without rebuilding the whole table.
        """
        return {
            "initialize":                  self._handle_initialize,
            "notifications/initialized":   self._handle_initialized,
            "tools/list":                  self._handle_list_tools,
            "tools/call":                  self._handle_call_tool,
            "ping":                        self._handle_ping,
        }

    # ── initialize ────────────────────────────────────────────────────

    def _handle_initialize(self, params: dict[str, Any]) -> dict[str, Any]:
        """MCP handshake — exchange capabilities.

        The client sends its protocol version and supported features.
        We respond with our identity + capabilities.

        Phase 2 v1: we only advertise `tools`.  Resources and prompts
        will be added in Phase 3 (Skills) and Phase 4 (Memory).

        Why protocolVersion "2024-11-05":
          This is the latest MCP spec version at the time of writing.  We
          hard-code it rather than reading from the client request because
          we only support one version.  If a client asks for an older version,
          it can choose to proceed or disconnect — the spec says servers
          SHOULD respond with their own version, not negotiate.
        """
        client_info = params.get("clientInfo", {})
        logger.info(
            "initialize: client=%s v=%s",
            client_info.get("name", "unknown"),
            params.get("protocolVersion", "unknown"),
        )
        return {
            "protocolVersion": PROTOCOL_VERSION,
            "serverInfo": {
                "name": SERVER_NAME,
                "version": SERVER_VERSION,
            },
            "capabilities": {
                "tools": {},  # empty dict = "we support tools" (no sub-capabilities yet)
            },
        }

    # ── notifications/initialized ─────────────────────────────────────

    def _handle_initialized(self, params: dict[str, Any]) -> None:
        """Client says "I've seen your capabilities, I'm ready."

        This is a Notification — no response expected.  We just log it.
        In future phases this is where we'd start background tasks,
        pre-warm model connections, etc.
        """
        logger.info("client ready — awaiting tool calls")

    # ── ping ──────────────────────────────────────────────────────────

    def _handle_ping(self, params: dict[str, Any]) -> dict:
        """Liveness check.  Return an empty object per the spec."""
        return {}

    # ── tools/list ────────────────────────────────────────────────────

    def _handle_list_tools(self, params: dict[str, Any]) -> dict[str, Any]:
        """Return all registered tools with their input schemas.

        The client calls this after initialize to discover what tools are
        available.  The returned list drives Claude Code's auto-complete
        and parameter validation.
        """
        logger.info("tools/list: %d tools", len(ALL_TOOL_SCHEMAS))
        return {"tools": ALL_TOOL_SCHEMAS}

    # ── tools/call ────────────────────────────────────────────────────

    def _handle_call_tool(self, params: dict[str, Any]) -> dict[str, Any]:
        """Execute a tool and return the result in MCP content format.

        params shape (MCP spec):
          {"name": "screen_grab", "arguments": {"source": "clipboard"}}

        Returns:
          {"content": [{"type": "text", "text": "..."} | {"type": "image", ...}]}

        Why asyncio.run() here:
          Tool handlers are async (they do httpx calls, file I/O, etc.).
          The main loop is sync (stdin.readline() is blocking).  We create
          a one-shot event loop to run the handler, then tear it down.
          asyncio.run() handles loop creation, execution, and cleanup —
          it's exactly the right tool for "run this coroutine in a sync
          context."
        """
        tool_name = params.get("name")
        arguments = params.get("arguments", {})

        if not tool_name:
            raise ValueError("缺少必需参数: 'name'（要调用哪个工具？）")

        handler = TOOL_HANDLERS.get(tool_name)
        if handler is None:
            raise ValueError(
                f"未知工具: '{tool_name}'。可用工具: {', '.join(TOOL_HANDLERS)}"
            )

        logger.info(
            "tools/call: %s args=%s",
            tool_name, {k: v[:50] if isinstance(v, str) and len(v) > 50 else v
                        for k, v in arguments.items()},
        )

        # Run the async handler in a one-shot event loop.
        result = asyncio.run(handler(arguments, memory_store=self.memory_store))

        # Convert the tool's return dict into MCP's content array format.
        return _tool_result_to_content(result, tool_name)

    # ── response helpers ──────────────────────────────────────────────

    def _respond_ok(self, msg_id: int | str, result: Any) -> None:
        self.transport.write_message({
            "jsonrpc": "2.0",
            "id": msg_id,
            "result": result,
        })

    def _respond_error(
        self, msg_id: int | str, code: int, message: str, data: Any = None
    ) -> None:
        self.transport.write_message(make_error(msg_id, code, message, data))


# ── Tool result → MCP content format ─────────────────────────────────────


def _tool_result_to_content(
    result: dict[str, Any], tool_name: str
) -> dict[str, Any]:
    """Convert a tool's return dict into MCP's content array.

    MCP expects tool results as:
      {"content": [{"type": "text"|"image"|"resource", ...}, ...]}

    Conversion rules:
      - If the result has an "image_base64" key → image content item + a
        short text item with the metadata.
      - Otherwise → one text content item with the JSON result.

    This auto-detection lets tool authors return plain dicts without knowing
    about MCP's content format.
    """
    if "image_base64" in result:
        # Image result (screen_grab).
        b64 = result.pop("image_base64")
        width = result.pop("width", "?")
        height = result.pop("height", "?")
        mime = result.pop("mime", "image/png")
        source = result.pop("source", "unknown")

        content = [
            {
                "type": "image",
                "data": b64,
                "mimeType": mime,
            },
            {
                "type": "text",
                "text": (
                    f"截图成功：{width}×{height}，格式 {mime}，来源 {source}"
                ),
            },
        ]
        # If there are extra keys left over, append them as text too.
        if result:
            content.append({
                "type": "text",
                "text": json.dumps(result, ensure_ascii=False),
            })
        return {"content": content}

    # Text result (vision_qa, memory_recall, etc.).
    return {
        "content": [
            {
                "type": "text",
                "text": json.dumps(result, ensure_ascii=False, indent=2),
            }
        ]
    }
