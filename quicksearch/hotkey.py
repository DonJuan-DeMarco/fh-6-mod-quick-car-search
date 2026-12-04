"""System-wide hotkey for Windows, using the plain Win32 RegisterHotKey API.

This only asks Windows to tell us when a key combo is pressed. It does not
hook the keyboard, inject into the game, or read any other process.
On non-Windows systems start() returns False and the app stays visible.
"""

from __future__ import annotations

import sys
import threading
from typing import Callable

MOD_ALT = 0x0001
MOD_CONTROL = 0x0002
MOD_SHIFT = 0x0004
MOD_WIN = 0x0008
MOD_NOREPEAT = 0x4000
WM_HOTKEY = 0x0312
WM_QUIT = 0x0012

_MODS = {"ctrl": MOD_CONTROL, "control": MOD_CONTROL, "alt": MOD_ALT,
         "shift": MOD_SHIFT, "win": MOD_WIN}

_NAMED_KEYS = {
    "space": 0x20, "tab": 0x09, "enter": 0x0D, "esc": 0x1B, "escape": 0x1B,
    "insert": 0x2D, "ins": 0x2D, "delete": 0x2E, "del": 0x2E, "home": 0x24,
    "end": 0x23, "pageup": 0x21, "pagedown": 0x22, "pause": 0x13,
    "scrolllock": 0x91, "backquote": 0xC0, "`": 0xC0, "tilde": 0xC0,
}


class HotkeyError(ValueError):
    pass


def parse_hotkey(spec: str) -> tuple[int, int]:
    """'ctrl+shift+space' -> (modifiers, virtual key code)."""
    parts = [p.strip().lower() for p in spec.split("+") if p.strip()]
    if not parts:
        raise HotkeyError("empty hotkey")
    mods = 0
    for p in parts[:-1]:
        if p not in _MODS:
            raise HotkeyError(f"unknown modifier {p!r} in {spec!r}")
        mods |= _MODS[p]
    key = parts[-1]
    if key in _NAMED_KEYS:
        vk = _NAMED_KEYS[key]
    elif len(key) == 1 and key.isalnum():
        vk = ord(key.upper())
    elif key.startswith("f") and key[1:].isdigit() and 1 <= int(key[1:]) <= 24:
        vk = 0x70 + int(key[1:]) - 1
    else:
        raise HotkeyError(f"unknown key {key!r} in {spec!r}")
    return mods, vk


class GlobalHotkey:
    """Calls `callback` (from a background thread) when the combo is pressed."""

    def __init__(self, spec: str, callback: Callable[[], None]):
        self.spec = spec
        self.mods, self.vk = parse_hotkey(spec)
        self.callback = callback
        self._thread: threading.Thread | None = None
        self._thread_id: int | None = None
        self._ready = threading.Event()
        self.error: str | None = None

    def start(self) -> bool:
        if sys.platform != "win32":
            self.error = "global hotkey is only available on Windows"
            return False
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()
        self._ready.wait(2)
        return self.error is None

    def _run(self) -> None:
        import ctypes
        from ctypes import wintypes

        user32 = ctypes.windll.user32
        kernel32 = ctypes.windll.kernel32
        self._thread_id = kernel32.GetCurrentThreadId()
        if not user32.RegisterHotKey(None, 1, self.mods | MOD_NOREPEAT, self.vk):
            self.error = (f"could not register hotkey {self.spec!r} "
                          "(another app may already use it)")
            self._ready.set()
            return
        self._ready.set()
        msg = wintypes.MSG()
        try:
            while user32.GetMessageW(ctypes.byref(msg), None, 0, 0) > 0:
                if msg.message == WM_HOTKEY:
                    try:
                        self.callback()
                    except Exception:  # never let the listener thread die
                        pass
        finally:
            user32.UnregisterHotKey(None, 1)

    def stop(self) -> None:
        if sys.platform == "win32" and self._thread_id:
            import ctypes
            ctypes.windll.user32.PostThreadMessageW(self._thread_id, WM_QUIT, 0, 0)
