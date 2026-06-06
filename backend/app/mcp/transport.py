"""
stdio transport — read/write line-delimited JSON over stdin/stdout.

MCP's stdio transport convention:
  - Every message is exactly one JSON object on its own line.
  - The server reads from stdin, writes to stdout.
  - Stderr is reserved for logging (never MCP protocol data).

Design decisions:
  - Synchronous readline: stdin.readline() is a blocking OS call — wrapping it
    in asyncio adds complexity with zero throughput benefit.  Tool handlers that
    do real async work (HTTP calls) get their own event loop via asyncio.run().
  - MUST flush stdout after every write.  Python's line-buffering will hold
    the data until the buffer fills (~8 KiB), and the client hangs waiting for
    a response that never arrives.  Every write is followed by .flush().
  - If we later add HTTP transport, we write a new HttpTransport class with the
    same read_message() / write_message() interface.  The server loop stays
    untouched — the transport layer is truly pluggable.
"""
from __future__ import annotations

import json
import sys
from typing import Any


class StdioTransport:
    """Line-delimited JSON transport over stdin / stdout."""

    def read_message(self) -> dict[str, Any] | None:
        """Read one JSON-RPC message from stdin.  Returns None on EOF.

        Parse errors (bad JSON) are logged to stderr and the message is
        silently dropped — we can't respond because we couldn't parse the
        request id.  The MCP spec says the server should send a Parse Error
        response if possible, but without an id we have nothing to key on.
        """
        line = sys.stdin.readline()
        if not line:  # EOF
            return None
        line = line.strip()
        if not line:  # blank line — keepalive or noise
            return None

        try:
            return json.loads(line)
        except json.JSONDecodeError as exc:
            # Write the error to stderr so it shows up in Claude Code's logs
            # without corrupting the MCP protocol on stdout.
            print(
                f"[codemate-mcp] JSON parse error: {exc}",
                file=sys.stderr,
                flush=True,
            )
            # Try to extract an id from the malformed line so we can send an
            # error response.  Best-effort — if the line is completely garbled
            # we can't recover.
            try:
                # Use a quick heuristic: look for "id" near the start.
                import re

                m = re.search(r'"id"\s*:\s*(\d+|"[^"]*")', line)
                if m:
                    raw_id = m.group(1)
                    msg_id: int | str = (
                        int(raw_id) if raw_id.isdigit() else raw_id.strip('"')
                    )
                    self.write_message({
                        "jsonrpc": "2.0",
                        "id": msg_id,
                        "error": {
                            "code": -32700,
                            "message": "Parse error",
                            "data": str(exc),
                        },
                    })
            except Exception:
                pass  # completely garbled — nothing we can do
            return None

    def write_message(self, data: dict[str, Any]) -> None:
        """Write one JSON-RPC message to stdout.

        ensure_ascii=False so CJK characters don't turn into \\uXXXX escapes.
        default=str as a last-resort fallback for non-serializable objects.
        """
        encoded = json.dumps(data, ensure_ascii=False, default=str)
        sys.stdout.write(encoded + "\n")
        sys.stdout.flush()  # CRITICAL — without this the client hangs
