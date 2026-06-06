"""
screen_grab tool — capture an image from the Windows clipboard (primary) or
the full screen via mss (fallback).

Clipboard-first design (the key UX insight):
  Claude Code runs in a terminal.  If screen_grab called mss to capture the
  whole screen, it would photograph itself — a useless ouroboros.

  Clipboard solves this:
    1.  User presses Win+Shift+S, drags a region → image lands on clipboard.
    2.  User asks Claude Code to analyse the screenshot.
    3.  Claude Code calls screen_grab(source="clipboard") → reads clipboard.

  The user decides *what* the AI sees, with pixel precision, using a built-in
  Windows shortcut.  Zero additional tools to install.

Screen fallback:
  Useful when Claude Code runs headless / on a remote machine, or when the
  user genuinely wants a whole-desktop capture.  Uses the `mss` library which
  wraps the OS-native screen-capture API (DXGI on Windows, CoreGraphics on
  macOS, X11 on Linux).
"""
from __future__ import annotations

import base64
import io
import logging
from typing import Any

from PIL import Image, ImageGrab

logger = logging.getLogger(__name__)


async def screen_grab(
    arguments: dict[str, Any],
    **kwargs: Any,
) -> dict[str, Any]:
    """Capture an image and return it as base64-encoded PNG.

    Args:
        arguments: {"source": "clipboard" | "screen"}  (clipboard is default)

    Returns:
        {"image_base64": "...", "width": 1920, "height": 1080,
         "mime": "image/png", "source": "clipboard"}
    """
    source = arguments.get("source", "clipboard")

    if source == "clipboard":
        return _grab_from_clipboard()
    elif source == "screen":
        return _grab_from_screen()
    else:
        raise ValueError(
            f"不支持的 source 参数: '{source}'，请使用 'clipboard' 或 'screen'"
        )


# ── clipboard ─────────────────────────────────────────────────────────────

def _grab_from_clipboard() -> dict[str, Any]:
    """Read an image from the Windows clipboard.

    PIL.ImageGrab.grabclipboard() returns:
      - A PIL.Image if the clipboard holds a bitmap.
      - A list of file paths if the user copied files in Explorer.
      - None if the clipboard is empty.

    We explicitly check for an Image instance and give a clear Chinese-language
    error if the clipboard doesn't have the right content.
    """
    img = ImageGrab.grabclipboard()

    if img is None:
        raise RuntimeError(
            "剪贴板中没有图片。请先按 Win+Shift+S 框选屏幕区域，"
            "然后再调用此工具。"
        )

    if isinstance(img, list):
        # User copied files, not an image.
        raise RuntimeError(
            f"剪贴板里是文件列表（{len(img)} 个文件），不是图片。"
            "请用 Win+Shift+S 截图后再试。"
        )

    if not isinstance(img, Image.Image):
        raise RuntimeError(
            f"剪贴板内容类型不支持（{type(img).__name__}）。"
            "请用 Win+Shift+S 截图后再试。"
        )

    buf = io.BytesIO()
    # PNG for lossless — code and text screenshots need pixel-perfect edges.
    img.save(buf, format="PNG", optimize=True)
    b64 = base64.b64encode(buf.getvalue()).decode("ascii")

    logger.info(
        "screen_grab clipboard: %dx%d, b64_len=%d (~%.0f KB)",
        img.width, img.height, len(b64), len(b64) / 1024,
    )
    return {
        "image_base64": b64,
        "width": img.width,
        "height": img.height,
        "mime": "image/png",
        "source": "clipboard",
    }


# ── screen (mss) ──────────────────────────────────────────────────────────

def _grab_from_screen() -> dict[str, Any]:
    """Capture the primary monitor via mss.

    mss returns a raw BGRA pixel buffer.  We convert it to a PIL Image so we
    can encode to PNG consistently — the same output format as clipboard mode.
    """
    import mss

    with mss.mss() as sct:
        # monitors[0] = combined virtual desktop
        # monitors[1] = primary monitor (what most users think of as "my screen")
        monitor = sct.monitors[1]
        screenshot = sct.grab(monitor)

    # mss raw pixels are BGRA; PIL expects RGB when using the "BGRX" raw decoder.
    img = Image.frombytes("RGB", screenshot.size, screenshot.bgra, "raw", "BGRX")

    buf = io.BytesIO()
    img.save(buf, format="PNG", optimize=True)
    b64 = base64.b64encode(buf.getvalue()).decode("ascii")

    logger.info(
        "screen_grab screen: %dx%d, b64_len=%d (~%.0f KB)",
        screenshot.width, screenshot.height, len(b64), len(b64) / 1024,
    )
    return {
        "image_base64": b64,
        "width": screenshot.width,
        "height": screenshot.height,
        "mime": "image/png",
        "source": "screen",
    }
