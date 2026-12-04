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
    except (TypeError, ValueError) as e:
        return dict(DEFAULTS), f"config.json ignored: {e}"
    return cfg, None
