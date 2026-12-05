"""Find a car in FH6's car list by reading the screen, then point at it.

Layout this is built for (FH6 "My Cars", from screenshots):
  * a row of brand tabs near the top, with ◀ ▶ arrows at both ends;
  * a horizontally scrolling grid of cards, grouped by brand, newest year
    first within a brand (column by column);
  * each card starts with the model name, then a "<year> <BRAND>" line.

Steps: screenshot -> OCR -> if the car's card is visible, click it.
Otherwise, when the footer shows the game's "Backspace Jump to ..." hint, use
the game's own menus: X to sort by manufacturer if the list is grouped by
something a card can't tell (class, value, ...), Backspace to open the group
panel and click the car's brand (or decade), then step through that group
with the arrow keys. Without the hint: click the brand's tab (paging the tab
row with the arrows until it shows), then step through that brand.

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
SCROLL_KEYS = 3                 # arrow presses per scroll: 4 columns show, so each view overlaps the last

_SUB_RE = re.compile(r"^\s*([12]\d{3})\s+(.+?)\s*$")
_CYRILLIC = str.maketrans("АВСЕНІКМОРТХУаеорсухіЗз", "ABCEHIKMOPTXYaeopcyxi33")


def clean(text: str) -> tuple[str, bool]:
    """Normalize OCR text; also report whether the game cut it short ('...')."""
    text = text.translate(_CYRILLIC).strip()
    truncated = text.endswith(("...", "…", ".."))
    text = text.rstrip(".… ")
    return normalize(text), truncated


# OCR mixes up these in short titles (i8 -> "18", 850CSi -> "850CSl"); compare
# both sides with them folded together.
_FOLD = str.maketrans("ilo", "110")


def _same(ocr_text: str, real: str, min_ratio: float = 0.82) -> bool:
    t, truncated = clean(ocr_text)
    r = normalize(real)
    t, r = t.translate(_FOLD), r.translate(_FOLD)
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


def _index_in(order: list[str], text: str) -> int | None:
    """Position of an OCR'd tab name in the brand order (handles 'AMG TRANSPORT...')."""
    t, _ = clean(text)
    best, best_r = None, 0.0
    for i, name in enumerate(order):
        if _same(text, name, 0.8):
            r = difflib.SequenceMatcher(None, t, normalize(name)).ratio()
            if r > best_r:
                best, best_r = i, r
    return best


def tab_action(tabs: list[Tab], make: str, w: int, h: int, order: list[str] | None = None):
    """('click', x, y) on the brand's tab, ('page', x, y) to move the tab row
    towards it, or None if the brand can't be in this list.

    The tab row wraps around (after the last brand comes the first). Clicking
    a tab makes it the selected one, shown second from the left, so clicking
    the right-most visible tab moves ~4 brands at once while moving left only
    goes one brand per click. `order` (all brands, in the game's A-Z order)
    lets us pick the cheaper direction."""
    if not tabs:
        return None
    for t in tabs:
        if _same(t.text, make, 0.8):
            return ("click", t.x, t.y)
    left = ("page", tabs[0].x, tabs[0].y)
    right = ("page", tabs[-1].x, tabs[-1].y)
    if len(tabs) < 3:     # too little read to aim at a tab; use the arrows
        left = ("page", int(LEFT_ARROW[0] * w), int(LEFT_ARROW[1] * h))
        right = ("page", int(RIGHT_ARROW[0] * w), int(RIGHT_ARROW[1] * h))
    if order:
        target = _index_in(order, make)
        seen = [i for i in (_index_in(order, t.text) for t in tabs) if i is not None]
        if target is not None and seen:
            n = len(order)
            first, last = seen[0], seen[-1]
            d_right = (target - last) % n
            d_left = (first - target) % n
            step_right = max(1, len(tabs) - 2)
            clicks_right = -(-d_right // step_right)
            return right if clicks_right <= d_left else left
    target = _sort_key(make)
    first, last = _sort_key(tabs[0].text), _sort_key(tabs[-1].text)
    if target < first:
        return left
    if target > last[:len(target)] or target > last:
        return right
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
    def read(self, img, box: tuple[int, int, int, int] | None = None) -> list[Line]: ...
    def click(self, x: int, y: int) -> None: ...
    def point(self, x: int, y: int) -> None: ...
    def key(self, name: str, times: int = 1) -> None: ...
    def wait(self, seconds: float) -> None: ...


def tab_box(w: int, h: int) -> tuple[int, int, int, int]:
    # A little taller than the tab row: OCR reads text better with some margin.
    return (0, int(0.08 * h), w, int(0.24 * h))


def _flip(d: str) -> str:
    return "left" if d == "right" else "right"


# ---------------------------------------------------------- the game's own menus
# The footer says how the list is grouped ("Backspace Jump to Manufacturer");
# Backspace opens a panel of those groups and X opens "Sort Selection".
FOOTER_Y = 0.88                 # key-hint bar below this
PANEL_TITLE_Y = (0.12, 0.36)    # the green title bar of a panel / the sort menu
PANEL_X = (0.12, 0.88)
PANEL_BOTTOM = 0.86
PANEL_PAGE = 11                 # arrow presses that scroll a group panel by most of a page
SORTS = {"manufacturer": "Manufacturer", "class": "Performance Class", "year": "Year", "value": "Value",
         "type": "Car Type", "country": "Country", "recent": "Recently Added"}
NATIVE_SORTS = ("manufacturer", "year")   # sorts whose groups we can tell from a card


def _starts_like(text: str, label: str) -> bool:
    t, _ = clean(text)
    k = normalize(label)
    return t.startswith(k) or difflib.SequenceMatcher(None, t[:len(k)], k).ratio() >= 0.8


def find_sort(lines: list[Line], w: int, h: int) -> str | None:
    """How the list is grouped, from the footer's 'Jump to ...' hint, or None."""
    for ln in lines:
        if ln.cy < FOOTER_Y * h:
            continue
        t, _ = clean(ln.text)
        i = t.find("jump to ")
        if i < 0:
            continue
        rest = t[i + len("jump to "):]
        for key, label in SORTS.items():
            if _starts_like(rest, label):
                return key
    return None


def find_panel(lines: list[Line], w: int, h: int) -> tuple[str | None, list[Line]]:
    """('sort selection' or a SORTS key, its entries) for an open panel, else (None, [])."""
    titles = {"sort selection": "Sort Selection", **SORTS}
    best = None
    for ln in lines:
        if not (PANEL_TITLE_Y[0] * h <= ln.cy <= PANEL_TITLE_Y[1] * h and abs(ln.cx - w / 2) < 0.1 * w):
            continue
        t, _ = clean(ln.text)
        for key, label in titles.items():
            if t == normalize(label):
                best = (key, ln)
    if best is None:
        return None, []
    key, tl = best
    cells = [ln for ln in lines if ln is not tl and tl.cy + 0.02 * h < ln.cy < PANEL_BOTTOM * h
             and PANEL_X[0] * w <= ln.cx <= PANEL_X[1] * w]
    return key, cells


def _best_cell(cells: list[Line], label: str) -> Line | None:
    hits = [c for c in cells if _same(c.text, label, 0.9)]   # panel text is big and clean
    if not hits:
        return None
    k = normalize(label)
    return max(hits, key=lambda c: difflib.SequenceMatcher(None, clean(c.text)[0], k).ratio())


def _read_panel(io: Screen):
    img = io.grab()
    w, h = img.size
    return find_panel(io.read(img), w, h)


def group_label(car: Car, sort: str) -> str:
    return car.make if sort == "manufacturer" else f"{car.year // 10 * 10}S"


def _member(sort: str, car: Car):
    """(is this card in the car's group?, can we tell for this card?)"""
    if sort == "manufacturer":
        return (lambda c: brand_matches(c, car)), (lambda c: bool(c.brand))
    decade = (car.year or 0) // 10
    return (lambda c: c.year is not None and c.year // 10 == decade), (lambda c: c.year is not None)


def _scan(car: Car, io: Screen, sort: str, click_card: bool, max_steps: int, log) -> tuple[bool, str]:
    """Right after jumping to the car's group: step right through it (then
    back left, to be safe) until the car shows up or the group ends."""
    member, known = _member(sort, car)
    not_here = f"{car.title} isn't in this list"
    direction, turned, last_view, blank = "right", False, None, 0
    for step in range(max_steps):
        img = io.grab()
        w, h = img.size
        cards = find_cards(io.read(img), w, h)
        log(f"scan {step}: {[c.title + ' / ' + str(c.year) for c in cards]}")
        if not cards and blank < 2:
            blank += 1
            io.wait(0.3)
            continue
        hits = sorted((c for c in cards if card_matches(c, car)), key=lambda c: c.year is None)
        if hits:
            c = hits[0]
            (io.click if click_card else io.point)(c.x, c.y)
            return True, f"✓ {car.title}"
        mine = [c for c in cards if member(c)]
        if not mine and last_view is None:
            return False, not_here       # the group's first view has none of it: it's empty
        sure = [c for c in cards if known(c)]
        edge = (sure[-1] if direction == "right" else sure[0]) if sure else None
        view = [(c.title, c.year) for c in cards]
        if not mine or edge is None or not member(edge) or view == last_view:
            if turned:
                return False, not_here
            turned = True
            direction = _flip(direction)
            log(f"  end of the group reached, turning {direction}")
        last_view = view
        io.key(direction, SCROLL_KEYS)
        io.wait(0.25)
    return False, f"Gave up looking for {car.title}"


def jump_with_menus(car: Car, io: Screen, sort: str, click_card: bool = True, max_steps: int = 60,
                    log: Callable[[str], None] = lambda s: None) -> tuple[bool, str] | None:
    """Use the game's Sort (X) and Jump (Backspace) panels. None = the panels
    didn't show up as expected; the caller falls back to the tab row."""
    if sort not in NATIVE_SORTS:
        # Groups like performance class or value can't be told from the car
        # list's data (upgrades change the class): sort by manufacturer.
        log(f"  sorted by {SORTS[sort]}; switching to Manufacturer")
        io.key("x")
        io.wait(0.4)
        key, cells = _read_panel(io)
        cell = _best_cell(cells, "Manufacturer") if key == "sort selection" else None
        if cell is None:
            log(f"  sort menu not found (saw {key})")
            if key:
                io.key("esc")
                io.wait(0.3)
            return None
        io.click(int(cell.cx), int(cell.cy))
        io.wait(0.6)
        sort = "manufacturer"
    if sort == "year" and not car.year:
        return None
    label = group_label(car, sort)
    io.key("backspace")
    io.wait(0.4)
    key, cells = _read_panel(io)
    if key != sort:
        log(f"  jump panel not found (saw {key})")
        if key:
            io.key("esc")
            io.wait(0.3)
        return None
    for direction in ("down", "up"):
        seen, still = None, 0
        for _ in range(14):
            cell = _best_cell(cells, label)
            if cell is not None:
                log(f"  jump panel: {cell.text}")
                io.click(int(cell.cx), int(cell.cy))
                io.wait(0.6)
                return _scan(car, io, sort, click_card, max_steps, log)
            names = [c.text for c in cells]
            # The highlight first travels to the edge of the view before the
            # panel scrolls: only twice the same view means its end.
            still = still + 1 if names == seen else 0
            if still >= 2:
                break
            seen = names
            io.key(direction, PANEL_PAGE)
            io.wait(0.3)
            key, cells = _read_panel(io)
    io.key("esc")
    io.wait(0.3)
    if sort == "manufacturer":
        return False, f"No {car.make} cars in this list"
    return False, f"No cars from the {label.lower()} in this list"


def jump_to(car: Car, io: Screen, click_card: bool = True, order: list[str] | None = None,
            max_steps: int = 80, log: Callable[[str], None] = lambda s: None) -> tuple[bool, str]:
    """Drive the car list to `car`. Returns (found, message for the user).

    Phase 1 reads the whole screen: maybe the car is already visible.
    Phase 2 reads only the tab row (much faster) while moving it to the brand.
    Phase 3 reads the whole screen again and scrolls within the brand: one way
    until the brand ends, then back the other way, because the list may be
    sorted by anything (year, PI, name, date bought)."""
    phase = "look"
    # First look: the car may be on screen already; the footer tells the sort.
    img = io.grab()
    w, h = img.size
    lines = io.read(img)
    for _ in range(2):
        if find_cards(lines, w, h) or find_tabs(lines, w, h):
            break
        io.wait(0.3)     # caught a fade or a transition: look again
        img = io.grab()
        lines = io.read(img)
    cards = find_cards(lines, w, h)
    log(f"look: {[c.title + ' / ' + str(c.year) for c in cards]}")
    hits = sorted((c for c in cards if card_matches(c, car)), key=lambda c: c.year is None)
    if hits:
        c = hits[0]
        (io.click if click_card else io.point)(c.x, c.y)
        return True, f"✓ {car.title}"
    sort = find_sort(lines, w, h)
    if sort is not None:
        log(f"  list sorted by {SORTS[sort]}")
        res = jump_with_menus(car, io, sort, click_card, max_steps, log)
        if res is not None:
            return res
    direction = None          # scrolling within the brand
    turned = False
    last_view = None
    last_tabs: list[str] = []
    stalls = 0
    blank = 0
    not_here = f"{car.title} isn't in this list"
    for step in range(max_steps):
        reuse = step == 0 and sort is None    # nothing changed since the look above
        if not reuse:
            img = io.grab()
            w, h = img.size
        if phase == "tabs":
            lines = io.read(img, tab_box(w, h))
            cards = []
            if not find_tabs(lines, w, h):
                # The tab row may still be sliding, or the cropped read came
                # back empty: wait a moment and read the whole screen instead.
                log("  tab row unreadable, retrying with a full read")
                io.wait(0.2)
                img = io.grab()
                lines = io.read(img)
        else:
            if not reuse:
                lines = io.read(img)
            cards = find_cards(lines, w, h)
            log(f"step {step}: {[c.title + ' / ' + str(c.year) for c in cards]}")
            if not cards and not find_tabs(lines, w, h) and blank < 2:
                blank += 1    # caught a fade or a transition: look again
                io.wait(0.3)
                continue
            hits = sorted((c for c in cards if card_matches(c, car)), key=lambda c: c.year is None)
            if hits:      # prefer cards whose year was read too
                c = hits[0]
                (io.click if click_card else io.point)(c.x, c.y)
                return True, f"✓ {car.title}"
            mine = [c for c in cards if brand_matches(c, car)]
            if mine or direction:
                if direction is None:
                    # Right after a tab click the brand starts at the left edge;
                    # otherwise guess from the years (newest first is the default sort).
                    direction = "right" if phase == "cards" else (scroll_direction(cards, car) or "right")
                branded = [c for c in cards if c.brand]
                edge = (branded[-1] if direction == "right" else branded[0]) if branded else None
                view = [(c.title, c.year) for c in cards]
                if not mine or edge is None or not brand_matches(edge, car) or view == last_view:
                    # This end of the brand (or of the list) is reached.
                    if turned:
                        return False, not_here
                    turned = True
                    direction = _flip(direction)
                    log(f"  end of {car.make} reached, turning {direction}")
                last_view = view
                io.key(direction, SCROLL_KEYS)
                io.wait(0.25)
                continue
        tabs = find_tabs(lines, w, h)
        names = [t.text for t in tabs]
        log(f"  tabs: {names}")
        if names and names == last_tabs:
            stalls += 1
            if stalls >= 3:
                return False, f"The brand tabs stopped moving; couldn't reach {car.make}"
        else:
            stalls = 0
        last_tabs = names
        act = tab_action(tabs, car.make, w, h, order)
        if act is None:
            if not tabs and not cards:
                return False, "Couldn't read the car list here"
            return False, f"No {car.make} cars in this list"
        kind, x, y = act
        io.click(x, y)
        if kind == "click":
            phase = "cards"
            io.wait(0.35)    # let the grid slide over
        else:
            phase = "tabs"
            io.wait(0.3)    # let the tab row finish sliding before the next read
    return False, f"Gave up looking for {car.title}"
