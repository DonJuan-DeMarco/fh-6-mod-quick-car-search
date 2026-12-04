"""Fuzzy car search, in the spirit of Dota 2's type-to-filter hero search.

Pure Python with no UI imports, so it can be unit-tested anywhere.

Query rules
-----------
* The query is split on spaces. Every word must match the car somewhere
  (make, model, year, aliases, built-in nicknames); results are ranked by how well.
* Per word, a match is ranked: exact word > word prefix > substring >
  initials ("gtr" -> "GT-R", "amg" -> "Mercedes-AMG") > loose subsequence.
* Punctuation and accents are ignored, so "gtr", "gt-r" and "GT R" all work.
* Filters (combine freely with words):
    c:s2  / class:a      only that PI class
    pi>800 / pi<700 / pi=900   PI comparison (>=, <= also accepted)
    y>2010 / year<1990       model year comparison
"""

from __future__ import annotations

import re
import unicodedata
from dataclasses import dataclass, field
from typing import Iterable

CLASS_ORDER = ["D", "C", "B", "A", "S1", "S2", "R", "X"]

_FILTER_RE = re.compile(r"^(c|class|pi|y|year)(:|>=|<=|>|<|=)(.+)$", re.IGNORECASE)
STRONG = 380  # scores below this come from the loose typo fallback
_NON_ALNUM = re.compile(r"[^a-z0-9]+")


def normalize(text: str) -> str:
    """Lowercase, strip accents, turn punctuation into spaces."""
    text = unicodedata.normalize("NFKD", text)
    text = "".join(ch for ch in text if not unicodedata.combining(ch))
    return _NON_ALNUM.sub(" ", text.lower()).strip()


@dataclass
class Car:
    id: str
    make: str
    model: str
    year: int | None = None
    car_class: str | None = None
    pi: int | None = None
    aliases: list[str] = field(default_factory=list)
    verified: bool = False
    type: str | None = None
    extra: dict = field(default_factory=dict)

    # Filled by build_index().
    _words: list[str] = field(default_factory=list, repr=False)
    _compact: str = field(default="", repr=False)
    _initials: str = field(default="", repr=False)

    @property
    def title(self) -> str:
        year = f"{self.year} " if self.year else ""
        return f"{year}{self.make} {self.model}"

    @property
    def name(self) -> str:
        return f"{self.make} {self.model}"


# Community nicknames that apply to every car of a make, so the data file
# only needs per-car ones (chassis codes, "godzilla", ...). Keys are
# normalized make names.
MAKE_NICKNAMES: dict[str, list[str]] = {
    "lamborghini": ["lambo"],
    "mercedes amg": ["merc", "mercedes", "benz"],
    "mercedes benz": ["merc", "benz"],
    "volkswagen": ["vw", "vdub"],
    "chevrolet": ["chevy"],
    "bmw": ["beemer", "bimmer"],
    "alfa romeo": ["alfa"],
    "aston martin": ["aston", "am"],
    "rolls royce": ["rr", "rolls"],
    "land rover": ["landie", "lr"],
    "mclaren": ["macca"],
    "porsche": ["porker"],
    "koenigsegg": ["kegg"],
    "volvo": ["swedish brick"],
    "mitsubishi": ["mitsu", "mitsi"],
    "nissan": ["nis"],
    "toyota": ["yota"],
    "gordon murray automotive": ["gma"],
    "hennessey": ["hpe"],
    "de tomaso": ["detomaso"],
    "mini": ["cooper"],
    "fiat": ["fix it again tony"],
    "datsun": ["nissan"],
    "eunos": ["mazda"],
    "autozam": ["mazda"],
    "gr": ["toyota", "gazoo"],
    "srt": ["dodge"],
}

# Nicknames tied to a word in the model name.
MODEL_WORD_NICKNAMES: dict[str, list[str]] = {
    "corvette": ["vette"],
    "mustang": ["stang"],
    "beetle": ["bug"],
    "camaro": ["maro"],
    "lancer": ["evo"],
    "impreza": ["scooby"],
    "sprinter": ["hachiroku"],
    "civic": ["ctr"] ,
    "huracan": ["hura"],
    "aventador": ["aventa"],
}


def build_index(car: Car) -> Car:
    """Precompute the words a query is matched against."""
    make = normalize(car.make)
    model = normalize(car.model)
    words: list[str] = make.split() + model.split()
    # Joined neighbours, so "gtr" is an exact hit on "GT-R" and "rx7" on "RX-7".
    mw = model.split()
    words += [a + b for a, b in zip(mw, mw[1:]) if len(a) + len(b) <= 8]
    # Nicknames and other extras come after, so name words win ties.
    extras: list[str] = list(car.aliases)
    extras += MAKE_NICKNAMES.get(make, [])
    for w in model.split():
        extras += MODEL_WORD_NICKNAMES.get(w, [])
    if car.year:
        extras.append(str(car.year))
    for p in extras:
        for w in normalize(p).split():
            if w not in words:
                words.append(w)
    car._words = words
    car._compact = make.replace(" ", "") + model.replace(" ", "")
    # Initials of make + model only: "fgt" -> Ford GT, "ams" -> Aston Martin S...
    car._initials = "".join(w[0] for w in (make + " " + model).split())
    return car


# ---------------------------------------------------------------- scoring

def _subsequence_score(needle: str, hay: str) -> int:
    """Score a loose in-order character match; 0 if not a subsequence.
    Rewards contiguous runs so 'snna' still finds 'senna' but ranks low."""
    pos = -1
    score = 0
    run = 0
    for ch in needle:
        nxt = hay.find(ch, pos + 1)
        if nxt < 0:
            return 0
        run = run + 1 if nxt == pos + 1 else 1
        score += run
        pos = nxt
    return score


def score_token(token: str, car: Car) -> int:
    """How well one query word matches a car. 0 means no match."""
    best = 0
    for i, w in enumerate(car._words):
        # Earlier words (make, then model) get a tiny tie-break bonus.
        bonus = max(0, 5 - i)
        if w == token:
            best = max(best, 1000 + bonus)
        elif w.startswith(token):
            # Shorter remaining tail = closer to exact.
            best = max(best, 800 + bonus - min(len(w) - len(token), 50))
        elif token in w:
            best = max(best, 500 + bonus)
    if best:
        return best
    if token in car._compact:  # "gtr" in "nissangtr", "rx7" in "mazdarx7"
        return 450
    if len(token) >= 2 and car._initials.startswith(token):
        return 420
    if len(token) >= 2 and token in car._initials:
        return 380
    # Loose fallback for typos/skipped letters: must start like one of the
    # car's words and keep some letters together, so noise stays out.
    if len(token) < 3 or token[0] not in car._initials:
        return 0
    sub = _subsequence_score(token, car._compact)
    if sub > len(token):
        return 100 + sub
    return 0


# ---------------------------------------------------------------- filters

def _cmp(op: str, value: int | None, target: int) -> bool:
    if value is None:
        return False
    return {
        ">": value > target,
        "<": value < target,
        ">=": value >= target,
        "<=": value <= target,
        "=": value == target,
        ":": value == target,
    }[op]


def parse_query(query: str) -> tuple[list[str], list]:
    """Split a raw query into plain words and filter callables."""
    words: list[str] = []
    filters: list = []
    for raw in query.split():
        m = _FILTER_RE.match(raw)
        if m:
            key, op, val = m.group(1).lower(), m.group(2), m.group(3)
            if key in ("c", "class"):
                wanted = val.upper()
                filters.append(lambda car, w=wanted: (car.car_class or "").upper() == w)
                continue
            if val.isdigit():
                n = int(val)
                if key == "pi":
                    filters.append(lambda car, o=op, n=n: _cmp(o, car.pi, n))
                else:
                    filters.append(lambda car, o=op, n=n: _cmp(o, car.year, n))
                continue
        norm = normalize(raw)
        if norm:
            words.extend(norm.split())
    return words, filters


def search(cars: Iterable[Car], query: str, limit: int | None = 50) -> list[Car]:
    """Return cars matching the query, best first."""
    words, filters = parse_query(query)
    scored: list[tuple[int, Car]] = []
    fuzzy: list[tuple[int, Car]] = []
    for car in cars:
        if not all(f(car) for f in filters):
            continue
        total = 0
        loose = False
        for w in words:
            s = score_token(w, car)
            if not s:
                break
            loose = loose or s < STRONG
            total += s
        else:
            (fuzzy if loose else scored).append((total, car))
    # Loose typo matches only appear when nothing matches properly, so
    # "supra" doesn't drag in "Super Duty" but "kngsg" still finds Koenigsegg.
    if not scored:
        scored = fuzzy
    # Best score first, then alphabetical so the list is stable while typing.
    scored.sort(key=lambda t: (-t[0], t[1].make.lower(), t[1].model.lower(), t[1].year or 0))
    result = [c for _, c in scored]
    return result[:limit] if limit else result
