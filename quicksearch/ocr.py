"""Read text (with positions) from a screenshot.

On Windows this uses the OCR engine built into Windows 10/11
(Windows.Media.Ocr) through the `winrt-*` Python packages, so nothing is
downloaded at runtime. For development on other systems it falls back to the
`tesseract` command if it is installed.
"""

from __future__ import annotations

import csv
import io
import shutil
import subprocess
import sys
from dataclasses import dataclass


@dataclass
class Word:
    text: str
    x: int
    y: int
    w: int
    h: int


@dataclass
class Line:
    text: str
    x: int
    y: int
    w: int
    h: int

    @property
    def cx(self) -> float:
        return self.x + self.w / 2

    @property
    def cy(self) -> float:
        return self.y + self.h / 2


class OcrUnavailable(RuntimeError):
    pass


def group_lines(words: list[Word]) -> list[Line]:
    """Join words that sit on the same baseline and close together into lines.
    Done ourselves (not trusting the engine's lines) so both backends behave
    the same: card titles side by side must stay separate."""
    words = sorted((w for w in words if w.text.strip()), key=lambda w: (w.x, w.y))
    rows: list[list[Word]] = []
    for w in words:
        for row in rows:
            r = row[-1]
            same_row = abs((r.y + r.h / 2) - (w.y + w.h / 2)) < max(r.h, w.h) * 0.6
            close = 0 <= w.x - (r.x + r.w) < max(r.h, w.h) * 1.2
            if same_row and close:
                row.append(w)
                break
        else:
            rows.append([w])
    lines = []
    for row in rows:
        row.sort(key=lambda w: w.x)
        x0 = min(w.x for w in row)
        y0 = min(w.y for w in row)
        x1 = max(w.x + w.w for w in row)
        y1 = max(w.y + w.h for w in row)
        lines.append(Line(" ".join(w.text for w in row), x0, y0, x1 - x0, y1 - y0))
    return lines


# ------------------------------------------------------------------ Windows

_engine = None


def _windows_engine():
    global _engine
    if _engine is not None:
        return _engine
    try:
        from winrt.windows.globalization import Language
        from winrt.windows.media.ocr import OcrEngine
    except ImportError as e:  # pragma: no cover - Windows only
        raise OcrUnavailable(f"Windows OCR packages missing ({e})")
    eng = None
    for tag in ("en-US", "en-GB", "en"):
        try:
            lang = Language(tag)
            if OcrEngine.is_language_supported(lang):
                eng = OcrEngine.try_create_from_language(lang)
                if eng:
                    break
        except Exception:
            pass
    if eng is None:
        eng = OcrEngine.try_create_from_user_profile_languages()
    if eng is None:
        raise OcrUnavailable(
            "Windows has no OCR language installed. Add English in Settings > "
            "Time & language > Language, or run as admin: "
            "Add-WindowsCapability -Online -Name \"Language.OCR~~~en-US~0.0.1.0\"")
    _engine = eng
    return eng


def _windows_words(img) -> list[Word]:  # pragma: no cover - Windows only
    import asyncio

    from winrt.windows.graphics.imaging import BitmapPixelFormat, SoftwareBitmap
    from winrt.windows.storage.streams import DataWriter

    eng = _windows_engine()
    rgba = img.convert("RGBA")
    # Windows OCR caps image size; downscale big screens and map back.
    from winrt.windows.media.ocr import OcrEngine
    try:
        max_dim = int(OcrEngine.max_image_dimension)
    except Exception:
        max_dim = 2600
    scale = 1.0
    if max(rgba.size) > max_dim:
        scale = max_dim / max(rgba.size)
        rgba = rgba.resize((int(rgba.width * scale), int(rgba.height * scale)))
    writer = DataWriter()
    writer.write_bytes(rgba.tobytes())
    bmp = SoftwareBitmap.create_copy_from_buffer(
        writer.detach_buffer(), BitmapPixelFormat.RGBA8, rgba.width, rgba.height)

    async def run():
        return await eng.recognize_async(bmp)

    result = asyncio.run(run())
    words = []
    for line in result.lines:
        for w in line.words:
            r = w.bounding_rect
            words.append(Word(w.text, int(r.x / scale), int(r.y / scale),
                              int(r.width / scale), int(r.height / scale)))
    return words


# ------------------------------------------------------------------ tesseract

def _tesseract_words(img) -> list[Word]:
    exe = shutil.which("tesseract")
    if not exe:
        raise OcrUnavailable("no OCR engine: tesseract not found")
    buf = io.BytesIO()
    img.convert("RGB").save(buf, format="PNG")
    out = subprocess.run([exe, "stdin", "stdout", "--psm", "11", "tsv"],
                         input=buf.getvalue(), capture_output=True, check=True).stdout
    words = []
    rows = csv.reader(io.StringIO(out.decode("utf-8", "replace")), delimiter="\t",
                      quoting=csv.QUOTE_NONE)
    next(rows, None)
    for r in rows:
        if len(r) < 12 or not r[11].strip():
            continue
        try:
            if float(r[10]) < 40:
                continue
            words.append(Word(r[11], int(r[6]), int(r[7]), int(r[8]), int(r[9])))
        except ValueError:
            pass
    return words


def read_lines(img) -> list[Line]:
    """OCR a PIL image into positioned text lines."""
    if sys.platform == "win32":
        words = _windows_words(img)
    else:
        words = _tesseract_words(img)
    return group_lines(words)
