"""Which keys go to the search and which go to the game.

Runs on the keyboard-hook thread, so it has no UI imports and is unit-testable.
"""

from __future__ import annotations

import queue

from . import win32

TOGGLE_KEYS = {"capslock": 0x14, "f1": 0x70, "f2": 0x71, "f3": 0x72, "f4": 0x73,
               "f5": 0x74, "f6": 0x75, "f7": 0x76, "f8": 0x77, "f9": 0x78,
               "f10": 0x79, "f11": 0x7A, "f12": 0x7B, "scrolllock": 0x91,
               "pause": 0x13, "insert": 0x2D, "backquote": 0xC0, "`": 0xC0}


def key_to_event(vk: int) -> tuple[str, str] | None:
    """Map a virtual key to a search event, or None if search ignores it."""
    if 0x41 <= vk <= 0x5A:
        return ("char", chr(vk).lower())
    if 0x30 <= vk <= 0x39:
        return ("char", chr(vk))
    if win32.VK_NUMPAD0 <= vk <= win32.VK_NUMPAD9:
        return ("char", str(vk - win32.VK_NUMPAD0))
    return {
        win32.VK_SPACE: ("char", " "),
        win32.VK_OEM_MINUS: ("char", "-"),
        win32.VK_BACK: ("back", ""),
        win32.VK_RETURN: ("enter", ""),
        win32.VK_ESCAPE: ("esc", ""),
        win32.VK_UP: ("move", "-1"),
        win32.VK_DOWN: ("move", "1"),
        win32.VK_PRIOR: ("move", "-5"),
        win32.VK_NEXT: ("move", "5"),
    }.get(vk)


class KeyRouter:
    """Runs on the keyboard-hook thread: decides which keys the game gets.
    Kept free of Tk calls; talks to the UI only through a queue."""

    def __init__(self, toggle_vk: int, events: "queue.Queue[tuple[str, str]]",
                 is_game_focused):
        self.toggle_vk = toggle_vk
        self.events = events
        self.is_game_focused = is_game_focused
        self.search_mode = False
        self._swallowed: set[int] = set()

    def decide(self, vk: int, down: bool) -> bool:
        if not down:
            if vk in self._swallowed:
                self._swallowed.discard(vk)
                return True       # game never saw the press, hide the release too
            return False
        ctrl = win32.key_is_down(win32.VK_CONTROL)
        alt = win32.key_is_down(win32.VK_MENU)
        shift = win32.key_is_down(win32.VK_SHIFT)
        if ctrl and shift and not alt and vk == 0x51:     # Ctrl+Shift+Q
            self.events.put(("quit", ""))
            return self._swallow(vk)
        if ctrl and shift and not alt and vk == 0x77:     # Ctrl+Shift+F8
            self.events.put(("calibrate", ""))
            return self._swallow(vk)
        if vk == self.toggle_vk and not ctrl and not alt:
            if self.search_mode or self.is_game_focused():
                self.set_mode(not self.search_mode, "key")
                return self._swallow(vk)
            return False
        if not self.search_mode:
            return False
        if ctrl or alt or win32.key_is_down(win32.VK_LWIN) or win32.key_is_down(win32.VK_RWIN):
            return False
        if not self.is_game_focused():
            self.set_mode(False, "focus")   # alt-tabbed away: give keys back
            return False
        ev = key_to_event(vk)
        if ev is None:
            return False
        self.events.put(ev)
        return self._swallow(vk)

    def set_mode(self, on: bool, why: str) -> None:
        if on != self.search_mode:
            self.search_mode = on
            self.events.put(("mode", f"{int(on)}:{why}"))

    def _swallow(self, vk: int) -> bool:
        self._swallowed.add(vk)
        return True
