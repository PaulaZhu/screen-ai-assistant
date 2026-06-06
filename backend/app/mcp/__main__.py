"""
Entry point: python -m app.mcp

This is what Claude Code executes when it spawns the MCP Server subprocess.
The command (configured in .claude/mcp.json) is:

    python -m app.mcp

which resolves to this file.  It's intentionally minimal — all the logic
lives in server.py so tests can import and exercise it without triggering
the stdio loop.
"""
from __future__ import annotations

import logging

from .server import MCPServer

# Log to stderr so it never contaminates the MCP protocol on stdout.
logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s %(levelname)s [codemate-mcp] %(message)s",
    datefmt="%H:%M:%S",
    stream=None,  # default = stderr
)

if __name__ == "__main__":
    server = MCPServer()
    server.run()
