"""Dota-style quick search drawn over the game.

Flow
  1. Focus Forza Horizon 6 and go to a car list.
  2. Tap Caps Lock: search mode on (a small "SEARCH" pill appears).
     Letters now go to the search instead of the game.
  3. Type: big text appears mid-screen with matching cars under it.
     Up/Down picks, Enter takes the highlighted car, Backspace edits,
     Esc clears (Esc again leaves search mode). Text clears itself after a
     few idle seconds, like Dota.
  4. Tap Caps Lock again (or Enter, by default) to give the keys back.

The overlay is a separate transparent window that can't be clicked and
never takes focus. Nothing is injected into the game or read from it.
"""

from __future__ import annotations

import logging
import queue
import sys
import threading
import time
import tkinter as tk
from tkinter import font as tkfont

from . import win32
from .config import load_config
from .data import DataError, app_dir, load_cars
from .keys import TOGGLE_KEYS, KeyRouter
from .search import Car, search

log = logging.getLogger("quicksearch")

CLASS_COLORS = {
    "D": "#3db7e4", "C": "#f2c230", "B": "#f08a24", "A": "#e2443a",
    "S1": "#a35bd6", "S2": "#2f6be0", "R": "#d94a9a", "X": "#2fbf71",
}
KEY = "#010203"          # painted pixels of this colour are see-through
ROW = "#1a1d24"
ROW_SEL = "#26344d"
ROW_EDGE = "#8fb4ff"
FG = "#f2f4f8"
FG_DIM = "#9aa1ae"
ACCENT = "#ffb000"
OUTLINE = "#0b0c0f"

class InGameOverlay:
    def __init__(self, root: tk.Tk, cars: list[Car], cfg: dict, demo: bool = False):
        self.root = root
        self.cars = cars
        self.cfg = cfg
        self.demo = demo
        self.events: queue.Queue[tuple[str, str]] = queue.Queue()
        self.query = ""
        self.results: list[Car] = []
        self.sel = 0
        self.last_input = 0.0
        self.toast_until = 0.0
        self.toast = ""
        self._game_focused = demo
        self.jumping = False
        self.matcher = None

        titles = [t.lower() for t in cfg["game_window_titles"]]
        self._titles = titles

        toggle = str(cfg["toggle_key"]).lower()
        self.toggle_name = toggle
        self.router = KeyRouter(TOGGLE_KEYS.get(toggle, 0x14), self.events, self.is_game_focused)

        self._build()
        self.hook = None
        if not demo:
            hook = win32.KeyboardHook(self.router.decide)
            if hook.start():
                self.hook = hook
            else:
                self.show_toast(hook.error or "keyboard hook failed", 10)
                log.error("hook: %s", hook.error)
        if cfg["auto_search_on_car_list"]:
            self._setup_matcher()
        self.root.after(30, self._pump)
        self.root.after(250, self._watch_focus)

    # ----------------------------------------------------------- window
    def _build(self) -> None:
        r = self.root
        r.overrideredirect(True)
        r.attributes("-topmost", True)
        sw, sh = r.winfo_screenwidth(), r.winfo_screenheight()
        self.sw, self.sh = sw, sh
        r.geometry(f"{sw}x{sh}+0+0")
        bg = KEY
        if self.demo and sys.platform != "win32":
            bg = "#2a3140"   # no colour-key transparency here; show on a backdrop
        else:
            try:
                r.attributes("-transparentcolor", KEY)
            except tk.TclError:
                pass
        r.configure(bg=bg)
        self.canvas = tk.Canvas(r, width=sw, height=sh, bg=bg, highlightthickness=0)
        self.canvas.pack(fill="both", expand=True)
        s = sh / 1080
        self.s = s
        fam = "Segoe UI" if sys.platform == "win32" else tkfont.nametofont("TkDefaultFont").actual("family")
        self.f_query = tkfont.Font(family=fam, size=-int(130 * s), weight="bold")
        self.f_row = tkfont.Font(family=fam, size=-int(30 * s), weight="bold")
        self.f_badge = tkfont.Font(family=fam, size=-int(22 * s), weight="bold")
        self.f_small = tkfont.Font(family=fam, size=-int(18 * s))
        self.f_pill = tkfont.Font(family=fam, size=-int(18 * s), weight="bold")
        r.update_idletasks()
        win32.make_click_through(r)
        self.render()

    def is_game_focused(self) -> bool:
        if self.demo or not self._titles:
            return True
        title = win32.foreground_title().lower()
        return any(t in title for t in self._titles)

    # ----------------------------------------------------------- events
    def _pump(self) -> None:
        changed = False
        try:
            while True:
                kind, val = self.events.get_nowait()
                self.handle(kind, val)
                changed = True
        except queue.Empty:
            pass
        now = time.monotonic()
        if self.query and now - self.last_input > self.cfg["clear_after_seconds"]:
            self.set_query("")
            changed = True
        if self.toast and now > self.toast_until:
            self.toast = ""
            changed = True
        if changed:
            self.render()
        self.root.after(30, self._pump)

    def handle(self, kind: str, val: str) -> None:
        self.last_input = time.monotonic()
        if kind == "char":
            if val == " " and not self.query:
                return
            self.set_query(self.query + val)
        elif kind == "back":
            self.set_query(self.query[:-1])
        elif kind == "move":
            if self.results:
                self.sel = max(0, min(len(self.results) - 1, self.sel + int(val)))
        elif kind == "esc":
            if self.query:
                self.set_query("")
            else:
                self.router.set_mode(False, "esc")
        elif kind == "enter":
            self.pick()
        elif kind == "mode":
            on, why = val.split(":", 1)
            on = on == "1"
            if not on:
                self.set_query("")
            if why not in ("pick",):   # keep the "picked" message visible
                self.show_toast("Search on" if on else "Search off", 1.0)
        elif kind == "jumped":
            ok, msg = val.split("|", 1)
            self.jumping = False
            self.root.deiconify()
            win32.make_click_through(self.root)
            self.show_toast(msg if ok == "1" else f"{msg}  (name copied)", 3.0)
        elif kind == "calibrate":
            self.calibrate()
        elif kind == "quit":
            self.quit()

    def set_query(self, q: str) -> None:
        self.query = q
        self.sel = 0
        self.results = search(self.cars, q, limit=self.cfg["overlay_results"]) if q.strip() else []

    def pick(self) -> None:
        if not self.results or self.jumping:
            return
        car = self.results[self.sel]
        self.root.clipboard_clear()
        self.root.clipboard_append(car.name)
        log.info("picked %s", car.id)
        self.set_query("")
        jump = self.cfg["jump_on_enter"] and not self.demo and sys.platform == "win32"
        if self.cfg["exit_search_after_pick"] or jump:
            self.router.set_mode(False, "pick")   # the game needs its keys back
        if not jump:
            self.show_toast(f"✓ {car.title}  (name copied)", 2.5)
            return
        # Hide the overlay so it isn't in the screenshots, then search the
        # game's list on a worker thread.
        self.jumping = True
        self.toast = ""
        self.render()
        self.root.withdraw()
        self.root.after(120, lambda: threading.Thread(
            target=self._jump_worker, args=(car,), daemon=True, name="jump").start())

    def _jump_worker(self, car: Car) -> None:
        from .jump import jump_to
        try:
            order = sorted({c.make.upper() for c in self.cars})
            t = time.perf_counter()
            ok, msg = jump_to(car, LiveScreen(self.cfg), click_card=self.cfg["jump_click"],
                              order=order, log=log.info)
            log.info("jump took %.1f s", time.perf_counter() - t)
        except Exception as e:  # OCR missing, etc.
            log.exception("jump failed")
            ok, msg = False, f"Jump failed: {e}"
        log.info("jump %s: %s", "ok" if ok else "failed", msg)
        self.events.put(("jumped", f"{int(ok)}|{msg}"))

    def show_toast(self, text: str, seconds: float) -> None:
        self.toast = text
        self.toast_until = time.monotonic() + seconds
        self.render()

    # ----------------------------------------------------------- auto mode
    def _setup_matcher(self) -> None:
        try:
            from .screen import ScreenMatcher
            self.matcher = ScreenMatcher(app_dir() / "calibration", self.cfg["screen_match_threshold"])
            self._auto_on = False
            self.root.after(500, self._watch_screen)
        except Exception as e:  # Pillow missing, etc.
            log.error("screen matching disabled: %s", e)
            self.show_toast(f"auto search disabled: {e}", 6)

    def calibrate(self) -> None:
        if not self.matcher:
            self.show_toast("turn on auto_search_on_car_list in config.json first", 4)
            return
        self.root.withdraw()      # don't photograph our own overlay
        self.root.update()
        self.root.after(150, self._calibrate_now)

    def _calibrate_now(self) -> None:
        n = self.matcher.add_reference()
        self.root.deiconify()
        win32.make_click_through(self.root)
        self.show_toast(f"Car list screen saved ({n} sample{'s' if n > 1 else ''})", 2.5)

    def _watch_screen(self) -> None:
        try:
            if self.matcher.calibrated and self._game_focused:
                hit = self.matcher.matches()
                if hit and not self._auto_on and not self.router.search_mode:
                    self._auto_on = True
                    self.router.set_mode(True, "auto")
                elif not hit and self._auto_on:
                    self._auto_on = False
                    self.router.set_mode(False, "auto")
        except Exception as e:
            log.error("screen check failed: %s", e)
        self.root.after(600, self._watch_screen)

    def _watch_focus(self) -> None:
        self._game_focused = self.is_game_focused()
        if not self._game_focused and self.router.search_mode:
            self.router.set_mode(False, "focus")
        self.root.after(250, self._watch_focus)

    # ----------------------------------------------------------- drawing
    def _text(self, x, y, text, font, fill, anchor="center", outline=2):
        c = self.canvas
        o = max(1, int(outline * self.s))
        for dx, dy in ((-o, 0), (o, 0), (0, -o), (0, o), (-o, -o), (o, o), (-o, o), (o, -o)):
            c.create_text(x + dx, y + dy, text=text, font=font, fill=OUTLINE, anchor=anchor)
        c.create_text(x, y, text=text, font=font, fill=fill, anchor=anchor)

    def render(self) -> None:
        c = self.canvas
        c.delete("all")
        s, cx = self.s, self.sw // 2
        mode = self.router.search_mode

        if mode and not self.query:
            label = f"SEARCH  ·  type a car  ·  {self.toggle_name.upper()} to exit"
            w = self.f_pill.measure(label) + int(36 * s)
            y = int(self.sh * 0.08)
            h = int(40 * s)
            c.create_rectangle(cx - w // 2, y, cx + w // 2, y + h, fill=ROW, outline=ACCENT, width=2)
            c.create_text(cx, y + h // 2, text=label, font=self.f_pill, fill=ACCENT)

        if self.query:
            qy = int(self.sh * 0.36)
            self._text(cx, qy, self.query.upper(), self.f_query, FG, outline=4)
            self._draw_results(cx, qy + int(95 * s))

        if self.toast:
            y = int(self.sh * 0.86)
            w = self.f_pill.measure(self.toast) + int(40 * s)
            h = int(44 * s)
            c.create_rectangle(cx - w // 2, y, cx + w // 2, y + h, fill=ROW, outline=ROW_EDGE, width=1)
            c.create_text(cx, y + h // 2, text=self.toast, font=self.f_pill, fill=FG)

    def _draw_results(self, cx: int, top: int) -> None:
        c, s = self.canvas, self.s
        w = int(620 * s)
        h = int(64 * s)
        gap = int(6 * s)
        x0, x1 = cx - w // 2, cx + w // 2
        if not self.results:
            self._text(cx, top + h // 2, "no match", self.f_row, FG_DIM)
            return
        n = self.cfg["overlay_rows"]
        start = max(0, min(self.sel - n // 2, len(self.results) - n))
        for i, car in enumerate(self.results[start:start + n]):
            idx = start + i
            y0 = top + i * (h + gap)
            sel = idx == self.sel
            c.create_rectangle(x0, y0, x1, y0 + h, fill=ROW_SEL if sel else ROW,
                               outline=ROW_EDGE if sel else ROW, width=max(1, int(2 * s)))
            cls = car.car_class or "?"
            bw = int(58 * s)
            c.create_rectangle(x0 + gap, y0 + gap, x0 + gap + bw, y0 + h - gap,
                               fill=CLASS_COLORS.get(cls, "#555b66"), outline="")
            c.create_text(x0 + gap + bw // 2, y0 + h // 2 - int(8 * s), text=cls,
                          font=self.f_badge, fill="#ffffff")
            c.create_text(x0 + gap + bw // 2, y0 + h // 2 + int(14 * s),
                          text=str(car.pi) if car.pi else "?", font=self.f_small, fill="#ffffff")
            max_w = w - bw - int(40 * s)
            name = car.name.upper()
            if self.f_row.measure(name) > max_w:
                while len(name) > 4 and self.f_row.measure(name + "…") > max_w:
                    name = name[:-1]
                name = name.rstrip() + "…"
            tx = x0 + gap + bw + int(16 * s)
            c.create_text(tx, y0 + h // 2 - int(6 * s), text=name, font=self.f_row,
                          fill=FG if sel else "#d4d8e0", anchor="w")
            c.create_text(tx, y0 + h // 2 + int(19 * s), text=f"{car.year or ''}  {car.type or ''}".strip(),
                          font=self.f_small, fill=FG_DIM, anchor="w")
        more = len(self.results) - (start + n)
        if more > 0:
            y = top + n * (h + gap) + int(14 * s)
            self._text(cx, y, f"+{more} more  ·  ↑↓ to browse", self.f_small, FG_DIM, outline=1)

    def quit(self) -> None:
        if self.hook:
            self.hook.stop()
        self.root.destroy()


class LiveScreen:
    """The real screen, mouse and keyboard, for jump.jump_to()."""

    def __init__(self, cfg: dict):
        self.cfg = cfg
        self.n = 0

    def grab(self):
        from PIL import ImageGrab
        img = ImageGrab.grab()
        if self.cfg.get("save_debug_screens"):
            self.n += 1
            folder = app_dir() / "debug"
            folder.mkdir(exist_ok=True)
            img.save(folder / f"jump-{int(time.time())}-{self.n}.png")
        return img

    def read(self, img, box=None):
        from .ocr import read_lines
        t = time.perf_counter()
        if box is None:
            lines = read_lines(img)
        else:
            x0, y0 = box[0], box[1]
            lines = read_lines(img.crop(box))
            for ln in lines:
                ln.x += x0
                ln.y += y0
        log.info("ocr %s: %.0f ms", "tabs" if box else "full", (time.perf_counter() - t) * 1000)
        return lines

    def click(self, x, y):
        win32.mouse_click(x, y)

    def point(self, x, y):
        win32.mouse_move(x, y)

    def key(self, name, times=1):
        win32.press_key(name, times)

    def wait(self, seconds):
        time.sleep(seconds)


def setup_logging() -> None:
    try:
        logging.basicConfig(filename=str(app_dir() / "quicksearch.log"), level=logging.INFO,
                            format="%(asctime)s %(levelname)s %(message)s")
    except OSError:
        logging.basicConfig(level=logging.INFO)


def main(demo: bool = False) -> int:
    win32.set_dpi_aware()
    setup_logging()
    cfg, warn = load_config()
    root = tk.Tk()
    try:
        cars, meta = load_cars(cfg["data_file"])
    except DataError as e:
        cars = []
        warn = str(e)
    ov = InGameOverlay(root, cars, cfg, demo=demo)
    if warn:
        ov.show_toast(warn, 10)
        log.warning(warn)
    else:
        ov.show_toast(f"FH6 Quick Search ready · {len(cars)} cars · {ov.toggle_name.upper()} to search", 4)
    if demo:
        _bind_demo_keys(root, ov)
    root.mainloop()
    return 0


def _bind_demo_keys(root: tk.Tk, ov: InGameOverlay) -> None:
    """Drive the overlay with Tk key events (for trying it without the game)."""
    root.overrideredirect(False)
    ov.router.search_mode = True

    def on_key(e):
        ks = e.keysym
        if len(e.char) == 1 and (e.char.isalnum() or e.char in " -"):
            ov.events.put(("char", e.char.lower()))
        elif ks in ("BackSpace", "Return", "Escape", "Up", "Down"):
            ov.events.put({"BackSpace": ("back", ""), "Return": ("enter", ""),
                           "Escape": ("esc", ""), "Up": ("move", "-1"),
                           "Down": ("move", "1")}[ks])
    root.bind("<Key>", on_key)
