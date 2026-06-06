"""
JSON Schema definitions for every MCP tool.

The server's `tools/list` handler returns this list verbatim.  MCP clients
(Claude Code, Cursor) use the inputSchema to know what arguments to pass
when calling `tools/call`.

Why centralized here rather than decorator-registered on each tool function:
  - Single source of truth — one file shows every tool's signature at a glance.
  - Separates "what the tool looks like to MCP clients" (this file) from "how
    the tool is implemented" (tools/*.py).  Changing the schema doesn't touch
    implementation code, and vice versa.
  - Phase 3 Skills will also need schema introspection — this becomes the
    project's tool-schema registry.
"""
from __future__ import annotations

# ═══════════════════════════════════════════════════════════════════════════
# screen_grab — capture screenshot from clipboard or full screen
# ═══════════════════════════════════════════════════════════════════════════

SCREEN_GRAB_SCHEMA = {
    "name": "screen_grab",
    "description": (
        "获取屏幕截图。默认从剪贴板读取图片（推荐：先按 Win+Shift+S 框选区域，"
        "图片自动进入剪贴板，然后调用此工具）。也可以直接截取全屏。"
        "返回 base64 编码的 PNG 图片。"
    ),
    "inputSchema": {
        "type": "object",
        "properties": {
            "source": {
                "type": "string",
                "enum": ["clipboard", "screen"],
                "default": "clipboard",
                "description": (
                    "图片来源。'clipboard' 从剪贴板读取（推荐，配合 Win+Shift+S 精准框选），"
                    "'screen' 截取主显示器全屏。"
                ),
            },
        },
    },
}

# ═══════════════════════════════════════════════════════════════════════════
# vision_qa — ask a question about an image
# ═══════════════════════════════════════════════════════════════════════════

VISION_QA_SCHEMA = {
    "name": "vision_qa",
    "description": (
        "对图片进行视觉问答。传入一张图片（base64 编码）和一个问题，"
        "AI 先提取图片中的文字（OCR），再基于提取的文字回答你的问题。"
        "典型流程：先用 screen_grab 获取截图 → 拿到 image_base64 → 传入此工具。"
    ),
    "inputSchema": {
        "type": "object",
        "properties": {
            "image_base64": {
                "type": "string",
                "description": "图片的 base64 编码字符串（不含 'data:' 前缀）。",
            },
            "question": {
                "type": "string",
                "description": "关于这张图片的问题，比如 '这段代码有什么 bug？' 或 '翻译这段文字'",
            },
            "image_mime": {
                "type": "string",
                "enum": ["image/png", "image/jpeg", "image/webp"],
                "default": "image/png",
                "description": "图片的 MIME 类型。",
            },
        },
        "required": ["image_base64", "question"],
    },
}

# ═══════════════════════════════════════════════════════════════════════════
# memory_recall — simple key-value memory
# ═══════════════════════════════════════════════════════════════════════════

MEMORY_RECALL_SCHEMA = {
    "name": "memory_recall",
    "description": (
        "简单的内存键值存储（记忆工具）。支持四种操作："
        "save（存一段文本）、recall（取一段文本）、list（列出所有键）、delete（删除）。"
        "数据存储在进程内存中，进程重启后丢失。适合临时记住用户偏好、上下文片段等。"
    ),
    "inputSchema": {
        "type": "object",
        "properties": {
            "action": {
                "type": "string",
                "enum": ["save", "recall", "list", "delete"],
                "description": "操作类型：save=存入, recall=取出, list=列出所有key, delete=删除",
            },
            "key": {
                "type": "string",
                "description": "键名（save / recall / delete 需要此参数）",
            },
            "value": {
                "type": "string",
                "description": "要存储的值（仅 save 需要此参数）",
            },
        },
        "required": ["action"],
    },
}

# ═══════════════════════════════════════════════════════════════════════════
# Registry — the single list consumed by the server's tools/list handler
# ═══════════════════════════════════════════════════════════════════════════

ALL_TOOL_SCHEMAS = [
    SCREEN_GRAB_SCHEMA,
    VISION_QA_SCHEMA,
    MEMORY_RECALL_SCHEMA,
]
