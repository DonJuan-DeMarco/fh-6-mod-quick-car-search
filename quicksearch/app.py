"""The overlay window: a small always-on-top search box with live results.

Keys while the window is focused
  type          filter instantly
  Up / Down     move the selection (PageUp / PageDown jump a page)
  Enter         copy "Make Model" of the selected car to the clipboard
  Esc           clear the search; press again to hide
  Ctrl+Q        quit
The global hotkey (default Ctrl+Shift+Space) shows or hides the window from
anywhere, including over the game in borderless/windowed mode.
"""

from __future__ import annotations

import queue
import sys
import tkinter as tk
from tkinter import font as tkfont

from .config import load_config
from .data import DataError, load_cars
from .hotkey import GlobalHotkey, HotkeyError
from .search import Car, search

# Approximate Forza class badge colours (guess, tweak to taste).
CLASS_COLORS = {
    "D": "#3db7e4", "C": "#f2c230", "B": "#f08a24", "A": "#e2443a",
    "S1": "#a35bd6", "S2": "#2f6be0", "R": "#d94a9a", "X": "#2fbf71",
}
BG = "#15171c"
BG_ROW = "#1d2027"
BG_SEL = "#2b3a55"
FG = "#e9ecf2"
FG_DIM = "#8a91a0"
ACCENT = "#ffb000"


class Overlay:
    def __init__(self, root: tk.Tk, cars: list[Car], meta: dict, cfg: dict, warnings: list[str]):
        self.root = root
        self.cars = cars
        self.meta = meta
        self.cfg = cfg
        self.results: list[Car] = []
        self.sel = 0
        self.top = 0
        self.visible = True
        self.events: queue.Queue[str] = queue.Queue()
        self._drag = (0, 0)

        self._build_window()
        self._build_widgets()
        self._bind_keys()
        self.refresh()
        if warnings:
            self.flash(" · ".join(warnings), error=True, ms=8000)

        self.hotkey = None
        try:
            hk = GlobalHotkey(cfg["hotkey"], lambda: self.events.put("toggle"))
            if hk.start():
                self.hotkey = hk
                self.hint.config(text=f"{cfg['hotkey']} to show/hide · Enter copies · Esc hides")
            elif sys.platform == "win32":
                self.flash(hk.error or "hotkey failed", error=True, ms=8000)
        except HotkeyError as e:
            self.flash(f"bad hotkey in config.json: {e}", error=True, ms=8000)

        self.root.after(50, self._poll_events)
        if cfg["start_hidden"] and self.hotkey:
            self.hide()
        else:
            self.show()

    # ------------------------------------------------------------ window
    def _build_window(self) -> None:
        r = self.root
        r.title("FH6 Quick Car Search")
        r.configure(bg=BG)
        r.overrideredirect(True)          # no title bar, like an in-game popup
        r.attributes("-topmost", True)
        try:
            r.attributes("-alpha", self.cfg["opacity"])
        except tk.TclError:
            pass
        r.update_idletasks()
        w = self.cfg["width"]
        x = (r.winfo_screenwidth() - w) // 2
        r.geometry(f"{w}x1+{x}+{self.cfg['top_offset']}")

    def _build_widgets(self) -> None:
        base = tkfont.nametofont("TkDefaultFont").actual("family")
        self.f_big = tkfont.Font(family=base, size=16)
        self.f_row = tkfont.Font(family=base, size=12)
        self.f_bold = tkfont.Font(family=base, size=11, weight="bold")
        self.f_small = tkfont.Font(family=base, size=9)

        outer = tk.Frame(self.root, bg=BG, highlightthickness=1, highlightbackground="#343a46")
        outer.pack(fill="both", expand=True)

        head = tk.Frame(outer, bg=BG)
        head.pack(fill="x", padx=10, pady=(10, 6))
        tk.Label(head, text="⌕", bg=BG, fg=ACCENT, font=self.f_big).pack(side="left", padx=(0, 6))
        self.query = tk.StringVar()
        self.entry = tk.Entry(head, textvariable=self.query, bg=BG_ROW, fg=FG, insertbackground=FG,
                              relief="flat", font=self.f_big)
        self.entry.pack(side="left", fill="x", expand=True, ipady=4)
        self.query.trace_add("write", lambda *_: self.refresh())

        self.rows_frame = tk.Frame(outer, bg=BG)
        self.rows_frame.pack(fill="both", expand=True, padx=10)
        self.rows = [self._make_row(i) for i in range(self.cfg["rows"])]

        foot = tk.Frame(outer, bg=BG)
        foot.pack(fill="x", padx=10, pady=(6, 8))
        self.status = tk.Label(foot, text="", bg=BG, fg=FG_DIM, font=self.f_small, anchor="w")
        self.status.pack(side="left")
        self.hint = tk.Label(foot, text="Enter copies · Esc hides · Ctrl+Q quits",
                             bg=BG, fg=FG_DIM, font=self.f_small, anchor="e")
        self.hint.pack(side="right")

        # Drag the window by its header or footer.
        for wdg in (head, foot, self.status, self.hint):
            wdg.bind("<ButtonPress-1>", self._drag_start)
            wdg.bind("<B1-Motion>", self._drag_move)

    def _make_row(self, i: int) -> dict:
        fr = tk.Frame(self.rows_frame, bg=BG_ROW)
        fr.pack(fill="x", pady=1)
        badge = tk.Label(fr, text="", width=3, font=self.f_bold, fg="#ffffff", bg=BG_ROW)
        badge.pack(side="left", padx=(6, 0), pady=3)
        pi = tk.Label(fr, text="", width=4, font=self.f_bold, fg=FG, bg=BG_ROW, anchor="w")
        pi.pack(side="left", padx=(4, 8))
        # Pack the right-hand label first so long names get clipped, not it.
        kind = tk.Label(fr, text="", font=self.f_small, fg=FG_DIM, bg=BG_ROW, anchor="e")
        kind.pack(side="right", padx=8)
        name = tk.Label(fr, text="", font=self.f_row, fg=FG, bg=BG_ROW, anchor="w")
        name.pack(side="left", fill="x", expand=True)
        row = {"frame": fr, "badge": badge, "pi": pi, "name": name, "kind": kind}
        for wdg in row.values():
            wdg.bind("<Button-1>", lambda e, i=i: self._click(i))
            wdg.bind("<Double-Button-1>", lambda e, i=i: (self._click(i), self.copy_selected()))
        return row

    # ------------------------------------------------------------ keys
    def _bind_keys(self) -> None:
        e = self.entry
        e.bind("<Down>", lambda _: self.move(1))
        e.bind("<Up>", lambda _: self.move(-1))
        e.bind("<Next>", lambda _: self.move(self.cfg["rows"]))
        e.bind("<Prior>", lambda _: self.move(-self.cfg["rows"]))
        e.bind("<Return>", lambda _: self.copy_selected())
        e.bind("<KP_Enter>", lambda _: self.copy_selected())
        e.bind("<Escape>", lambda _: self.escape())
        self.root.bind_all("<Control-q>", lambda _: self.quit())
        self.root.bind_all("<MouseWheel>", lambda ev: self.move(-1 if ev.delta > 0 else 1))
        self.root.bind_all("<Button-4>", lambda _: self.move(-1))
        self.root.bind_all("<Button-5>", lambda _: self.move(1))

    def _drag_start(self, ev) -> None:
        self._drag = (ev.x_root - self.root.winfo_x(), ev.y_root - self.root.winfo_y())

    def _drag_move(self, ev) -> None:
        dx, dy = self._drag
        self.root.geometry(f"+{ev.x_root - dx}+{ev.y_root - dy}")

    # ------------------------------------------------------------ logic
    def refresh(self) -> None:
        self.results = search(self.cars, self.query.get(), limit=self.cfg["max_results"])
        self.sel = 0
        self.top = 0
        self._render()

    def move(self, delta: int) -> str:
        if self.results:
            self.sel = max(0, min(len(self.results) - 1, self.sel + delta))
            n = self.cfg["rows"]
            if self.sel < self.top:
                self.top = self.sel
            elif self.sel >= self.top + n:
                self.top = self.sel - n + 1
            self._render()
        return "break"

    def _click(self, i: int) -> None:
        if self.top + i < len(self.results):
            self.sel = self.top + i
            self._render()
        self.entry.focus_set()

    def _render(self) -> None:
        n = self.cfg["rows"]
        shown = self.results[self.top:self.top + n]
        for i, row in enumerate(self.rows):
            if i < len(shown):
                car = shown[i]
                bg = BG_SEL if self.top + i == self.sel else BG_ROW
                fg = FG if car.verified else FG_DIM
                cls = car.car_class or "?"
                row["badge"].config(text=cls, bg=CLASS_COLORS.get(cls, "#555b66"))
                row["pi"].config(text=str(car.pi) if car.pi else "?", bg=bg, fg=fg)
                row["name"].config(text=car.title + ("" if car.verified else "  (unverified)"), bg=bg, fg=fg)
                row["kind"].config(text=car.type or "", bg=bg)
                row["frame"].config(bg=bg)
                if not row["frame"].winfo_ismapped():
                    row["frame"].pack(fill="x", pady=1)
            else:
                row["frame"].pack_forget()
        total = len(self.cars)
        if not self.query.get().strip():
            msg = f"{total} cars · type to search  (c:s2  pi>800  y<1990)"
        elif not self.results:
            msg = f"no match in {total} cars"
        else:
            more = "+" if len(self.results) >= self.cfg["max_results"] else ""
            msg = f"{len(self.results)}{more} of {total} · {self.sel + 1}/{len(self.results)}"
        self.status.config(text=msg, fg=FG_DIM)
        self.root.update_idletasks()
        self.root.geometry(f"{self.cfg['width']}x{self.root.winfo_reqheight()}")

    def copy_selected(self) -> str:
        if not self.results:
            return "break"
        car = self.results[self.sel]
        self.root.clipboard_clear()
        self.root.clipboard_append(car.name)
        self.flash(f"copied “{car.name}”")
        if self.cfg["hide_after_copy"] and self.hotkey:
            self.root.after(350, self.hide)
        return "break"

    def escape(self) -> str:
        if self.query.get():
            self.query.set("")
        elif self.hotkey:
            self.hide()
        return "break"

    def flash(self, text: str, error: bool = False, ms: int = 1500) -> None:
        self.status.config(text=text, fg="#ff6b6b" if error else ACCENT)
        self.root.after(ms, self._render)

    # ------------------------------------------------------------ show / hide
    def _poll_events(self) -> None:
        try:
            while True:
                if self.events.get_nowait() == "toggle":
                    self.hide() if self.visible else self.show()
        except queue.Empty:
            pass
        self.root.after(50, self._poll_events)

    def show(self) -> None:
        self.root.deiconify()
        self.root.attributes("-topmost", True)
        self.root.lift()
        self.visible = True
        _force_foreground(self.root)
        self.entry.focus_force()
        self.entry.select_range(0, "end")

    def hide(self) -> None:
        self.root.withdraw()
        self.visible = False

    def quit(self) -> None:
        if self.hotkey:
            self.hotkey.stop()
        self.root.destroy()


def _force_foreground(root: tk.Tk) -> None:
    """On Windows a borderless window needs a nudge to take keyboard focus."""
    if sys.platform != "win32":
        return
    try:
        import ctypes
        hwnd = ctypes.windll.user32.GetParent(root.winfo_id()) or root.winfo_id()
        ctypes.windll.user32.SetForegroundWindow(hwnd)
    except Exception:
        pass


def main() -> int:
    if sys.platform == "win32":
        try:  # crisp text on high-DPI screens
            import ctypes
            ctypes.windll.shcore.SetProcessDpiAwareness(1)
        except Exception:
            pass
    cfg, warn = load_config()
    warnings = [warn] if warn else []
    try:
        cars, meta = load_cars(cfg["data_file"])
    except DataError as e:
        cars, meta = [], {}
        warnings.append(str(e))
    if meta.get("path", "").endswith("sample-cars.json"):
        warnings.append("using placeholder sample data (data/cars.json not found)")
    root = tk.Tk()
    Overlay(root, cars, meta, cfg, warnings)
    root.mainloop()
    return 0
