"""User settings, read from config.json next to the app (all optional)."""

from __future__ import annotations

import json
from pathlib import Path

from .data import app_dir

DEFAULTS = {
    "hotkey": "ctrl+shift+space",  # press to show/hide the search box
    "opacity": 0.94,               # 0.3 - 1.0
    "max_results": 40,
    "width": 640,
    "rows": 12,
    "top_offset": 80,              # pixels from the top of the screen
    "hide_after_copy": True,       # Enter copies the car name, then hides
    "start_hidden": False,
    "data_file": None,             # path to an alternative cars.json
    # In-game overlay (default mode)
    "toggle_key": "capslock",      # capslock, f1-f12, scrolllock, pause, insert, backquote
    "game_window_titles": ["Forza Horizon 6"],  # search only works while one of these is focused; [] = any window
    "clear_after_seconds": 4.0,    # typed text clears after this long without a key
    "overlay_rows": 6,
    "overlay_results": 30,
    "exit_search_after_pick": True,  # Enter also turns search mode off
    "auto_search_on_car_list": False,  # turn search on by itself on the car list screen (needs calibration)
    "screen_match_threshold": 18.0,
    "jump_on_enter": True,         # Enter finds the car in the game's list (reads the screen, clicks for you)
    "jump_click": True,            # click the car's card; false = only move the mouse over it
    "save_debug_screens": False,   # keep the screenshots jump uses, in a "debug" folder
}


def load_config(path: Path | None = None) -> tuple[dict, str | None]:
    """Return (config, warning). Bad files fall back to defaults."""
    path = path or app_dir() / "config.json"
    cfg = dict(DEFAULTS)
    if not path.exists():
        return cfg, None
    try:
        user = json.loads(path.read_text(encoding="utf-8"))
        if not isinstance(user, dict):
            raise ValueError("top level must be an object")
    except (ValueError, OSError) as e:
        return cfg, f"config.json ignored: {e}"
    for k, v in user.items():
        if k in DEFAULTS:
            cfg[k] = v
    try:
        cfg["opacity"] = min(1.0, max(0.3, float(cfg["opacity"])))
        cfg["max_results"] = max(5, int(cfg["max_results"]))
        cfg["width"] = max(360, int(cfg["width"]))
        cfg["rows"] = max(3, int(cfg["rows"]))
        cfg["top_offset"] = int(cfg["top_offset"])
        cfg["clear_after_seconds"] = max(0.5, float(cfg["clear_after_seconds"]))
        cfg["overlay_rows"] = max(1, int(cfg["overlay_rows"]))
        cfg["overlay_results"] = max(cfg["overlay_rows"], int(cfg["overlay_results"]))
        cfg["screen_match_threshold"] = float(cfg["screen_match_threshold"])
        if isinstance(cfg["game_window_titles"], str):
            cfg["game_window_titles"] = [cfg["game_window_titles"]]
    except (TypeError, ValueError) as e:
        return dict(DEFAULTS), f"config.json ignored: {e}"
    return cfg, None
