"""Find a car in FH6's car list by reading the screen, then point at it.

Layout this is built for (FH6 "My Cars", from screenshots):
  * a row of brand tabs near the top, with ◀ ▶ arrows at both ends;
  * a horizontally scrolling grid of cards, grouped by brand, newest year
    first within a brand (column by column);
  * each card starts with the model name, then a "<year> <BRAND>" line.

Steps: screenshot -> OCR -> if the car's card is visible, click it.
Otherwise click the brand's tab (paging the tab row with the arrows until
it shows), then step through that brand's cards with the arrow keys.

Everything here works on plain data (OCR lines in, actions out), so it can
be tested against screenshots without the game.
"""

from __future__ import annotations

import difflib
import re
from dataclasses import dataclass
from typing import Callable, Protocol

from .ocr import Line
from .search import Car, normalize

# Where things are, as fractions of the screen (from 16:9 screenshots).
CARD_X_RANGE = (0.20, 0.92)     # fully visible cards (left info panel and cut-off edges excluded)
CARD_Y_RANGE = (0.18, 0.88)    # below this sits the key-hint bar
TAB_Y_RANGE = (0.12, 0.20)
TAB_X_RANGE = (0.08, 0.92)
LEFT_ARROW = (0.074, 0.164)
RIGHT_ARROW = (0.925, 0.164)
ROW_PITCH = 0.233               # distance between card rows
CLICK_BELOW_SUBTITLE = 0.09     # click the car picture, this far under the "<year> <brand>" line

_SUB_RE = re.compile(r"^\s*([12]\d{3})\s+(.+?)\s*$")
_CYRILLIC = str.maketrans("АВСЕНІКМОРТХУаеорсухі", "ABCEHIKMOPTXYaeopcyxi")


def clean(text: str) -> tuple[str, bool]:
    """Normalize OCR text; also report whether the game cut it short ('...')."""
    text = text.translate(_CYRILLIC).strip()
    truncated = text.endswith(("...", "…", ".."))
    text = text.rstrip(".… ")
    return normalize(text), truncated


def _same(ocr_text: str, real: str, min_ratio: float = 0.82) -> bool:
    t, truncated = clean(ocr_text)
    r = normalize(real)
    if not t:
        return False
    if t == r or t.replace(" ", "") == r.replace(" ", ""):
        return True
    if truncated and len(t) >= 4 and r.replace(" ", "").startswith(t.replace(" ", "")):
        return True
    if truncated and len(t) >= 4:
        r = r[:len(t) + 1]
    return difflib.SequenceMatcher(None, t, r).ratio() >= min_ratio


@dataclass
class Card:
    title: str
    year: int | None
    brand: str
    x: int          # where to click
    y: int


def find_cards(lines: list[Line], w: int, h: int) -> list[Card]:
    """Pair each '<year> <BRAND>' line with the model-name line just above it."""
    cards = []
    used: set[int] = set()
    for sub in lines:
        m = _SUB_RE.match(sub.text)
        if not m:
            continue
        if not (CARD_X_RANGE[0] * w <= sub.cx <= CARD_X_RANGE[1] * w):
            continue
        if not (CARD_Y_RANGE[0] * h <= sub.cy <= CARD_Y_RANGE[1] * h):
            continue
        best = None
        for t in lines:
            if t is sub:
                continue
            dy = sub.cy - t.cy
            if not (0.3 * sub.h <= dy <= 3.0 * sub.h):
                continue
            if abs(t.cx - sub.cx) > max(t.w, sub.w) * 0.6 + 0.02 * w:
                continue
            if best is None or dy < sub.cy - best.cy:
                best = t
        if best is None:
            continue
        cards.append(Card(best.text, int(m.group(1)), m.group(2),
                          int(sub.cx), int(sub.cy + CLICK_BELOW_SUBTITLE * h)))
        used.add(id(best))
        used.add(id(sub))
    cards += _title_only_cards(lines, cards, used, w, h)
    cards.sort(key=lambda c: (c.x, c.y))
    return cards


_NOT_TITLES = {"common", "rare", "epic", "legendary", "new", "forza edition", "unique"}


def _title_only_cards(lines, cards, used, w, h) -> list[Card]:
    """OCR sometimes drops the small grey '<year> <BRAND>' line. Fall back to
    big title-sized text in the card grid; take the brand from another card
    in the same column (a column only ever holds one brand)."""
    titles = [ln for ln in lines if id(ln) in used and not _SUB_RE.match(ln.text)]
    if not titles:
        return []
    th = sorted(t.h for t in titles)[len(titles) // 2]
    rows: list[float] = []
    for t in sorted(titles, key=lambda t: t.cy):
        if not rows or t.cy - rows[-1] > th:
            rows.append(t.cy)
    gaps = [b - a for a, b in zip(rows, rows[1:]) if b - a > 0.15 * h]
    pitch = min(gaps) if gaps else ROW_PITCH * h
    out = []
    for ln in lines:
        if id(ln) in used or _SUB_RE.match(ln.text):
            continue
        if not (CARD_X_RANGE[0] * w <= ln.cx <= CARD_X_RANGE[1] * w):
            continue
        if not (CARD_Y_RANGE[0] * h <= ln.cy <= CARD_Y_RANGE[1] * h):
            continue
        text, _ = clean(ln.text)
        if len(text) < 2 or text in _NOT_TITLES or not any(c.isalpha() for c in text):
            continue
        if not (0.85 * th <= ln.h <= 1.5 * th):
            continue
        # Titles line up in evenly spaced rows across the grid; text found in
        # car pictures doesn't.
        k = (ln.cy - rows[0]) / pitch
        if abs(k - round(k)) * pitch > 0.5 * th:
            continue
        if re.fullmatch(r"[a-z]{0,3} ?\d{3}", text):      # PI badges like "m 700"
            continue
        col = [c for c in cards if abs(c.x - ln.cx) < 0.06 * w]
        brand = col[0].brand if col else ""
        out.append(Card(ln.text, None, brand, int(ln.cx),
                        int(ln.cy + (CLICK_BELOW_SUBTITLE + 0.025) * h)))
    return out


def brand_matches(card: Card, car: Car) -> bool:
    return _same(card.brand, car.make, 0.8)


def card_matches(card: Card, car: Car) -> bool:
    if car.year and card.year and card.year != car.year:
        return False
    if not card.brand:      # title-only card with no brand known: be strict
        return _same(card.title, car.model, 0.95)
    return brand_matches(card, car) and _same(card.title, car.model)


@dataclass
class Tab:
    text: str
    x: int
    y: int


def find_tabs(lines: list[Line], w: int, h: int) -> list[Tab]:
    tabs = []
    for ln in lines:
        if not (TAB_Y_RANGE[0] * h <= ln.cy <= TAB_Y_RANGE[1] * h):
            continue
        # Tab separators sometimes come back as "|" and glue tabs together.
        pos = 0
        n = max(1, len(ln.text))
        for part in ln.text.split("|"):
            start, pos = pos, pos + len(part) + 1
            text, _ = clean(part)
            if len(text) < 2 or not any(ch.isalpha() for ch in text):
                continue
            cx = ln.x + ln.w * (start + len(part) / 2) / n
            if TAB_X_RANGE[0] * w <= cx <= TAB_X_RANGE[1] * w:
                tabs.append(Tab(part.strip(), int(cx), int(ln.cy)))
    tabs.sort(key=lambda t: t.x)
    return tabs


def _sort_key(name: str) -> str:
    return clean(name)[0].replace(" ", "")


def tab_action(tabs: list[Tab], make: str, w: int, h: int):
    """('click', x, y) on the brand's tab, ('page', x, y) on an arrow, or None."""
    if not tabs:
        return None
    for t in tabs:
        if _same(t.text, make, 0.8):
            return ("click", t.x, t.y)
    target = _sort_key(make)
    first, last = _sort_key(tabs[0].text), _sort_key(tabs[-1].text)
    if target < first:
        return ("page", int(LEFT_ARROW[0] * w), int(LEFT_ARROW[1] * h))
    if target > last[:len(target)] or target > last:
        return ("page", int(RIGHT_ARROW[0] * w), int(RIGHT_ARROW[1] * h))
    return None   # should be between visible tabs but isn't: brand not in this list


def scroll_direction(cards: list[Card], car: Car) -> str | None:
    """Within the right brand, which way to scroll (newest first), or None."""
    same = [c for c in cards if brand_matches(c, car) and c.year]
    if not same or not car.year:
        return None
    years = [c.year for c in same]
    if car.year < min(years):
        return "right"
    if car.year > max(years):
        return "left"
    return None


class Screen(Protocol):
    def grab(self): ...
    def read(self, img) -> list[Line]: ...
    def click(self, x: int, y: int) -> None: ...
    def point(self, x: int, y: int) -> None: ...
    def key(self, name: str, times: int = 1) -> None: ...
    def wait(self, seconds: float) -> None: ...


def jump_to(car: Car, io: Screen, click_card: bool = True, max_steps: int = 24,
            log: Callable[[str], None] = lambda s: None) -> tuple[bool, str]:
    """Drive the car list to `car`. Returns (found, message for the user)."""
    pages = 0
    last_scroll = None
    for step in range(max_steps):
        img = io.grab()
        w, h = img.size
        lines = io.read(img)
        cards = find_cards(lines, w, h)
        log(f"step {step}: {len(cards)} cards, {[c.title + ' / ' + str(c.year) for c in cards]}")
        hits = sorted((c for c in cards if card_matches(c, car)), key=lambda c: c.year is None)
        if hits:      # prefer cards whose year was read too
            c = hits[0]
            (io.click if click_card else io.point)(c.x, c.y)
            return True, f"✓ {car.title}"
        if any(brand_matches(c, car) for c in cards):
            d = scroll_direction(cards, car)
            if d is None or (last_scroll and d != last_scroll):
                return False, f"{car.title} isn't in this list"
            last_scroll = d
            io.key(d, 3)
            io.wait(0.35)
            continue
        if last_scroll:   # scrolled out of the brand without finding it
            return False, f"{car.title} isn't in this list"
        tabs = find_tabs(lines, w, h)
        log(f"  tabs: {[t.text for t in tabs]}")
        act = tab_action(tabs, car.make, w, h)
        if act is None:
            if not tabs and not cards:
                return False, "Couldn't read the car list here"
            return False, f"No {car.make} cars in this list"
        kind, x, y = act
        if kind == "page":
            pages += 1
            if pages > 15:
                return False, f"Couldn't find the {car.make} tab"
        io.click(x, y)
        io.wait(0.45)
    return False, f"Gave up looking for {car.title}"
