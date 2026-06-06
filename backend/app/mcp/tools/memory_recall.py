"""
memory_recall tool — simple in-memory key-value store exposed as an MCP tool.

Actions: save, recall, list, delete.

Storage: process-local Python dict (MemoryStore).  Data disappears when the
MCP Server process exits.  Phase 4 upgrades the backing store to MySQL
without changing this file's interface.

Why an explicit action enum instead of four separate tools:
  MCP doesn't have a "resource" concept that fits key-value CRUD cleanly.
  Grouping the four operations under one tool keeps the tool list small
  (3 tools total) and the action parameter naturally documents the available
  operations in the inputSchema enum.  If this tool grows complex in Phase 4
  we can split it — but for v1, four actions under one name is simpler.
"""
from __future__ import annotations

import logging
from typing import Any

from ..memory_store import MemoryStore

logger = logging.getLogger(__name__)


async def memory_recall(
    arguments: dict[str, Any],
    *,
    memory_store: MemoryStore,
    **kwargs: Any,
) -> dict[str, Any]:
    """Execute a memory operation.

    The `memory_store` parameter is injected by the server — all tool calls
    within the same process share one MemoryStore instance.  This is the
    simplest possible "shared state" pattern: no DI framework, no global
    variable — just a constructor argument threaded through by the server loop.

    Args:
        arguments:
            {action: "save"|"recall"|"list"|"delete", key?: str, value?: str}
        memory_store:
            The shared MemoryStore instance, injected by MCPServer.

    Returns:
        A dict whose shape depends on the action:
          save   → {status: "saved", key: str}
          recall → {key: str, value: str|null, found: bool}
          list   → {keys: [str], count: int}
          delete → {status: "deleted"|"not_found", key: str}
    """
    action: str = arguments["action"]

    if action == "save":
        key = _require(arguments, "key", "save")
        value = _require(arguments, "value", "save")
        memory_store.save(key, value)
        logger.info("memory save: key='%s' val_len=%d", key, len(value))
        return {"status": "saved", "key": key}

    elif action == "recall":
        key = _require(arguments, "key", "recall")
        value = memory_store.recall(key)
        found = value is not None
        logger.info("memory recall: key='%s' found=%s", key, found)
        return {"key": key, "value": value, "found": found}

    elif action == "list":
        keys = memory_store.list_keys()
        logger.info("memory list: count=%d", len(keys))
        return {"keys": keys, "count": len(keys)}

    elif action == "delete":
        key = _require(arguments, "key", "delete")
        existed = memory_store.delete(key)
        logger.info("memory delete: key='%s' existed=%s", key, existed)
        return {"status": "deleted" if existed else "not_found", "key": key}

    else:
        raise ValueError(
            f"未知的 action: '{action}'。支持的操作：save, recall, list, delete"
        )


def _require(args: dict[str, Any], key: str, context: str) -> str:
    """Validate that a required string argument is present and non-empty.

    MCP tools/call receives arguments as a dict — Pydantic doesn't validate
    them.  We do lightweight validation here so the error message is in
    Chinese and tells the user exactly what's missing.
    """
    value = args.get(key)
    if not value:
        raise ValueError(f"{context} 操作需要提供 '{key}' 参数")
    if not isinstance(value, str):
        raise ValueError(
            f"{context} 操作的 '{key}' 参数必须是字符串，收到了 {type(value).__name__}"
        )
    return value
