"""
Tool registry: tool name → async handler function.

The server's tools/call dispatcher looks up the tool name in TOOL_HANDLERS
and calls the matching function with (arguments, memory_store=...).

To add a new tool:
  1.  Create tools/new_tool.py with an async handler function.
  2.  Add its JSON Schema to tool_schemas.py.
  3.  Register it here in TOOL_HANDLERS.
  4.  The server picks it up automatically — no other code changes needed.
"""
from __future__ import annotations

from typing import Any, Awaitable, Callable

from .screen_grab import screen_grab
from .vision_qa import vision_qa
from .memory_recall import memory_recall

# Handler type: async callable that receives (arguments: dict, **dependencies)
# and returns a dict that will be wrapped into the MCP tool result.
ToolHandler = Callable[..., Awaitable[dict[str, Any]]]

TOOL_HANDLERS: dict[str, ToolHandler] = {
    "screen_grab": screen_grab,
    "vision_qa": vision_qa,
    "memory_recall": memory_recall,
}
