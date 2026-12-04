"""Recognise "the game is showing its car list" by comparing a tiny screen
thumbnail against reference captures the user takes once (calibration).

Screen capture is a plain desktop screenshot (Pillow's ImageGrab), the same
as the Snipping Tool; it doesn't touch the game process.

Why thumbnails: the car list's frame (header, tabs, side panels, colours)
stays the same while the car tiles change, so a heavily downscaled,
grayscale image of the screen still looks alike from car to car, but is
very different from driving or the map. This is a heuristic: tune
`screen_match_threshold` in config.json if it misfires.
"""

from __future__ import annotations

from pathlib import Path

THUMB = (64, 36)


def _thumb(img):
    from PIL import Image
    return img.convert("L").resize(THUMB, Image.BILINEAR)


def _diff(a, b) -> float:
    """Mean absolute difference, 0 (same) .. 255."""
    pa, pb = a.tobytes(), b.tobytes()
    return sum(abs(x - y) for x, y in zip(pa, pb)) / len(pa)


def grab_thumb():
    from PIL import ImageGrab
    return _thumb(ImageGrab.grab())


class ScreenMatcher:
    def __init__(self, folder: Path, threshold: float = 18.0):
        self.folder = Path(folder)
        self.threshold = threshold
        self.refs = []
        self.load()

    def load(self) -> None:
        from PIL import Image
        self.refs = []
        if self.folder.is_dir():
            for p in sorted(self.folder.glob("ref-*.png")):
                try:
                    self.refs.append(_thumb(Image.open(p)))
                except OSError:
                    pass

    @property
    def calibrated(self) -> bool:
        return bool(self.refs)

    def add_reference(self) -> int:
        """Save the current screen as another 'car list' example."""
        from PIL import ImageGrab
        self.folder.mkdir(parents=True, exist_ok=True)
        img = ImageGrab.grab()
        n = len(list(self.folder.glob("ref-*.png"))) + 1
        # Store a small version only; no need to keep full screenshots.
        img.convert("RGB").resize((320, 180)).save(self.folder / f"ref-{n:02d}.png")
        self.load()
        return len(self.refs)

    def clear(self) -> None:
        if self.folder.is_dir():
            for p in self.folder.glob("ref-*.png"):
                p.unlink()
        self.refs = []

    def score(self, thumb=None) -> float:
        """Best (lowest) difference to any reference; 255 if none."""
        if not self.refs:
            return 255.0
        thumb = thumb if thumb is not None else grab_thumb()
        return min(_diff(thumb, r) for r in self.refs)

    def matches(self, thumb=None) -> bool:
        return self.score(thumb) <= self.threshold
