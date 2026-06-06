"""
In-process key-value store backing the memory_recall MCP tool.

Phase 2 v1: Python dict + threading.RLock        (this file)
Phase 4:    MySQL-backed store (same interface)   (future)

Why RLock when stdin reads are linear and single-threaded:
  - Today there's zero concurrency, so the lock is never contended.
  - It costs nothing (one import, one context manager per method).
  - It documents intent: "this mutable state may be accessed from multiple
    threads in the future" (HTTP transport, concurrent tool calls).
  - It prevents a class of bugs (accidental concurrent dict mutation) that
    are painful to diagnose because they manifest non-deterministically.
"""
from __future__ import annotations

import threading


class MemoryStore:
    """Thread-safe in-memory key-value store.

    Usage:
        store = MemoryStore()
        store.save("api_port", "8000")
        value = store.recall("api_port")  # → "8000"
        keys = store.list_keys()          # → ["api_port"]
        store.delete("api_port")          # → True
    """

    def __init__(self) -> None:
        self._store: dict[str, str] = {}
        self._lock = threading.RLock()

    # ── CRUD ────────────────────────────────────────────────────────

    def save(self, key: str, value: str) -> None:
        """Store a value under `key`.  Silently overwrites if key exists."""
        with self._lock:
            self._store[key] = value

    def recall(self, key: str) -> str | None:
        """Return the value for `key`, or None if not found."""
        with self._lock:
            return self._store.get(key)

    def list_keys(self) -> list[str]:
        """Return a snapshot of all keys currently stored."""
        with self._lock:
            return list(self._store.keys())

    def delete(self, key: str) -> bool:
        """Remove `key`.  Returns True if it existed, False otherwise."""
        with self._lock:
            if key in self._store:
                del self._store[key]
                return True
            return False

    def __len__(self) -> int:
        with self._lock:
            return len(self._store)
