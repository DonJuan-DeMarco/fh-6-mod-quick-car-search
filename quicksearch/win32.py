"""Small Win32 helpers (ctypes only). Nothing here opens, reads or writes the
game's process: we look at the foreground window's title, capture the
screen the same way a screenshot tool does, and listen to the keyboard with
a standard low-level hook (the same mechanism AutoHotkey uses)."""

from __future__ import annotations

import sys
import threading
from typing import Callable

IS_WINDOWS = sys.platform == "win32"

if IS_WINDOWS:
    import ctypes
    from ctypes import wintypes

    user32 = ctypes.WinDLL("user32", use_last_error=True)
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

    LRESULT = ctypes.c_ssize_t
    HOOKPROC = ctypes.WINFUNCTYPE(LRESULT, ctypes.c_int, wintypes.WPARAM, wintypes.LPARAM)

    class KBDLLHOOKSTRUCT(ctypes.Structure):
        _fields_ = [("vkCode", wintypes.DWORD), ("scanCode", wintypes.DWORD),
                    ("flags", wintypes.DWORD), ("time", wintypes.DWORD),
                    ("dwExtraInfo", ctypes.c_size_t)]

    user32.SetWindowsHookExW.argtypes = [ctypes.c_int, HOOKPROC, wintypes.HINSTANCE, wintypes.DWORD]
    user32.SetWindowsHookExW.restype = wintypes.HHOOK
    user32.CallNextHookEx.argtypes = [wintypes.HHOOK, ctypes.c_int, wintypes.WPARAM, wintypes.LPARAM]
    user32.CallNextHookEx.restype = LRESULT
    user32.GetWindowLongPtrW.restype = ctypes.c_ssize_t
    user32.GetWindowLongPtrW.argtypes = [wintypes.HWND, ctypes.c_int]
    user32.SetWindowLongPtrW.restype = ctypes.c_ssize_t
    user32.SetWindowLongPtrW.argtypes = [wintypes.HWND, ctypes.c_int, ctypes.c_ssize_t]
    user32.GetForegroundWindow.restype = wintypes.HWND
    user32.GetParent.restype = wintypes.HWND
    user32.GetParent.argtypes = [wintypes.HWND]

WH_KEYBOARD_LL = 13
WM_KEYDOWN, WM_KEYUP, WM_SYSKEYDOWN, WM_SYSKEYUP = 0x100, 0x101, 0x104, 0x105
WM_QUIT = 0x0012
LLKHF_INJECTED = 0x10

GWL_EXSTYLE = -20
WS_EX_LAYERED = 0x00080000
WS_EX_TRANSPARENT = 0x00000020
WS_EX_NOACTIVATE = 0x08000000
WS_EX_TOOLWINDOW = 0x00000080
WS_EX_TOPMOST = 0x00000008

VK_BACK, VK_TAB, VK_RETURN, VK_ESCAPE, VK_SPACE = 0x08, 0x09, 0x0D, 0x1B, 0x20
VK_PRIOR, VK_NEXT, VK_UP, VK_DOWN = 0x21, 0x22, 0x26, 0x28
VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN = 0x10, 0x11, 0x12, 0x5B, 0x5C
VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU = 0xA2, 0xA3, 0xA4, 0xA5
VK_OEM_MINUS = 0xBD
VK_NUMPAD0, VK_NUMPAD9 = 0x60, 0x69


def foreground_title() -> str:
    """Title of the window that has focus ('' if none / not Windows)."""
    if not IS_WINDOWS:
        return ""
    hwnd = user32.GetForegroundWindow()
    if not hwnd:
        return ""
    n = user32.GetWindowTextLengthW(hwnd)
    buf = ctypes.create_unicode_buffer(n + 1)
    user32.GetWindowTextW(hwnd, buf, n + 1)
    return buf.value


def toplevel_hwnd(tk_widget) -> int:
    hwnd = tk_widget.winfo_id()
    if IS_WINDOWS:
        return user32.GetParent(hwnd) or hwnd
    return hwnd


def make_click_through(tk_widget) -> None:
    """Let mouse clicks pass through and never take focus from the game."""
    if not IS_WINDOWS:
        return
    hwnd = toplevel_hwnd(tk_widget)
    style = user32.GetWindowLongPtrW(hwnd, GWL_EXSTYLE)
    style |= WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST
    user32.SetWindowLongPtrW(hwnd, GWL_EXSTYLE, style)


def set_dpi_aware() -> None:
    if IS_WINDOWS:
        try:
            ctypes.windll.shcore.SetProcessDpiAwareness(2)
        except Exception:
            try:
                user32.SetProcessDPIAware()
            except Exception:
                pass


def key_is_down(vk: int) -> bool:
    return bool(IS_WINDOWS and user32.GetAsyncKeyState(vk) & 0x8000)


class KeyboardHook:
    """Global low-level keyboard hook on its own thread.

    `decide(vk, is_down)` runs on the hook thread for every real (not
    injected) key event and returns True to swallow the key so the game never
    sees it. It must be fast: Windows drops hooks that take ~300 ms+.
    """

    def __init__(self, decide: Callable[[int, bool], bool]):
        self.decide = decide
        self._thread: threading.Thread | None = None
        self._thread_id = 0
        self._ready = threading.Event()
        self.error: str | None = None
        self._proc = None  # keep a reference so it's not garbage collected

    def start(self) -> bool:
        if not IS_WINDOWS:
            self.error = "keyboard hook is only available on Windows"
            return False
        self._thread = threading.Thread(target=self._run, daemon=True, name="kbd-hook")
        self._thread.start()
        self._ready.wait(2)
        return self.error is None

    def _run(self) -> None:
        self._thread_id = kernel32.GetCurrentThreadId()

        def proc(n_code, w_param, l_param):
            if n_code == 0:
                kb = ctypes.cast(l_param, ctypes.POINTER(KBDLLHOOKSTRUCT)).contents
                if not kb.flags & LLKHF_INJECTED:
                    down = w_param in (WM_KEYDOWN, WM_SYSKEYDOWN)
                    try:
                        if self.decide(kb.vkCode, down):
                            return 1
                    except Exception:
                        pass
            return user32.CallNextHookEx(None, n_code, w_param, l_param)

        self._proc = HOOKPROC(proc)
        hook = user32.SetWindowsHookExW(WH_KEYBOARD_LL, self._proc, None, 0)
        if not hook:
            self.error = f"could not install keyboard hook (error {ctypes.get_last_error()})"
            self._ready.set()
            return
        self._ready.set()
        msg = wintypes.MSG()
        try:
            while user32.GetMessageW(ctypes.byref(msg), None, 0, 0) > 0:
                user32.TranslateMessage(ctypes.byref(msg))
                user32.DispatchMessageW(ctypes.byref(msg))
        finally:
            user32.UnhookWindowsHookEx(hook)

    def stop(self) -> None:
        if IS_WINDOWS and self._thread_id:
            user32.PostThreadMessageW(self._thread_id, WM_QUIT, 0, 0)


# ---------------------------------------------------------------- input
# Synthetic mouse/keyboard input (SendInput), used only by "jump to car".

INPUT_MOUSE, INPUT_KEYBOARD = 0, 1
MOUSEEVENTF_MOVE, MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP = 0x0001, 0x0002, 0x0004
MOUSEEVENTF_ABSOLUTE = 0x8000
KEYEVENTF_EXTENDEDKEY, KEYEVENTF_KEYUP, KEYEVENTF_SCANCODE = 0x0001, 0x0002, 0x0008

# name -> (scan code, extended)
SCANCODES = {"left": (0x4B, True), "right": (0x4D, True), "up": (0x48, True),
             "down": (0x50, True), "enter": (0x1C, False), "backspace": (0x0E, False),
             "x": (0x2D, False), "esc": (0x01, False)}

if IS_WINDOWS:
    class MOUSEINPUT(ctypes.Structure):
        _fields_ = [("dx", wintypes.LONG), ("dy", wintypes.LONG), ("mouseData", wintypes.DWORD),
                    ("dwFlags", wintypes.DWORD), ("time", wintypes.DWORD),
                    ("dwExtraInfo", ctypes.c_size_t)]

    class KEYBDINPUT(ctypes.Structure):
        _fields_ = [("wVk", wintypes.WORD), ("wScan", wintypes.WORD), ("dwFlags", wintypes.DWORD),
                    ("time", wintypes.DWORD), ("dwExtraInfo", ctypes.c_size_t)]

    class HARDWAREINPUT(ctypes.Structure):
        _fields_ = [("uMsg", wintypes.DWORD), ("wParamL", wintypes.WORD), ("wParamH", wintypes.WORD)]

    class _INPUTUNION(ctypes.Union):
        _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT), ("hi", HARDWAREINPUT)]

    class INPUT(ctypes.Structure):
        _fields_ = [("type", wintypes.DWORD), ("u", _INPUTUNION)]

    user32.SendInput.argtypes = [wintypes.UINT, ctypes.POINTER(INPUT), ctypes.c_int]
    user32.SendInput.restype = wintypes.UINT


def _send(*inputs) -> None:
    arr = (INPUT * len(inputs))(*inputs)
    user32.SendInput(len(inputs), arr, ctypes.sizeof(INPUT))


def _mouse(flags: int, dx: int = 0, dy: int = 0):
    i = INPUT(type=INPUT_MOUSE)
    i.u.mi = MOUSEINPUT(dx, dy, 0, flags, 0, 0)
    return i


def mouse_move(x: int, y: int) -> None:
    """Move the cursor to screen pixel (x, y) on the primary monitor."""
    if not IS_WINDOWS:
        return
    sw = user32.GetSystemMetrics(0)
    sh = user32.GetSystemMetrics(1)
    user32.SetCursorPos(int(x), int(y))
    _send(_mouse(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE,
                 int(x * 65535 / max(1, sw - 1)), int(y * 65535 / max(1, sh - 1))))


def mouse_click(x: int, y: int, pause: float = 0.06) -> None:
    import time
    if not IS_WINDOWS:
        return
    mouse_move(x, y)
    time.sleep(pause)        # let the game register the hover first
    _send(_mouse(MOUSEEVENTF_LEFTDOWN))
    time.sleep(0.03)
    _send(_mouse(MOUSEEVENTF_LEFTUP))


def press_key(name: str, times: int = 1, pause: float = 0.08) -> None:
    import time
    if not IS_WINDOWS:
        return
    scan, ext = SCANCODES[name]
    flags = KEYEVENTF_SCANCODE | (KEYEVENTF_EXTENDEDKEY if ext else 0)
    for _ in range(times):
        down = INPUT(type=INPUT_KEYBOARD)
        down.u.ki = KEYBDINPUT(0, scan, flags, 0, 0)
        up = INPUT(type=INPUT_KEYBOARD)
        up.u.ki = KEYBDINPUT(0, scan, flags | KEYEVENTF_KEYUP, 0, 0)
        _send(down)
        time.sleep(0.03)
        _send(up)
        time.sleep(pause)
