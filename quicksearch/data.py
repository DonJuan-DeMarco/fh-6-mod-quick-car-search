"""Load the car list from data/cars.json.

Format (schema_version 1), agreed with the dataset work:

{
  "schema_version": 1,
  "game": "Forza Horizon 6",
  "updated": "YYYY-MM-DD",
  "sources": [{"id": "key", "url": "...", "note": "..."}],
  "cars": [
    {"id": "2019-mclaren-senna", "year": 2019, "make": "McLaren",
     "model": "Senna", "class": "S2", "pi": 998, "aliases": [],
     "verified": false, "source": "key", "notes": "..."}
  ]
}

Only id, make and model are required. Unknown keys are kept in Car.extra
and otherwise ignored, so the dataset can grow without breaking the app.
"""

from __future__ import annotations

import json
import os
import sys
from pathlib import Path

from .search import CLASS_ORDER, Car, build_index

KNOWN_KEYS = {"id", "make", "model", "year", "class", "pi", "aliases", "verified", "type"}


class DataError(ValueError):
    pass


def app_dir() -> Path:
    """Folder next to the .exe when frozen, else the repo root."""
    if getattr(sys, "frozen", False):
        return Path(sys.executable).resolve().parent
    return Path(__file__).resolve().parent.parent


def default_data_path() -> Path:
    env = os.environ.get("FH6QS_DATA")
    if env:
        return Path(env)
    real = app_dir() / "data" / "cars.json"
    if real.exists():
        return real
    return app_dir() / "data" / "sample-cars.json"


def _int_or_none(v, field_name: str, car_id: str) -> int | None:
    if v is None or v == "":
        return None
    try:
        return int(v)
    except (TypeError, ValueError):
        raise DataError(f"car {car_id!r}: {field_name} must be a number, got {v!r}")


def parse_car(raw: dict) -> Car:
    if not isinstance(raw, dict):
        raise DataError(f"each car must be an object, got {raw!r}")
    missing = [k for k in ("id", "make", "model") if not raw.get(k)]
    if missing:
        raise DataError(f"car {raw.get('id', raw)!r} is missing {', '.join(missing)}")
    car_id = str(raw["id"])
    cls = raw.get("class")
    if cls is not None:
        cls = str(cls).upper()
        if cls not in CLASS_ORDER:
            raise DataError(f"car {car_id!r}: unknown class {cls!r} (expected one of {CLASS_ORDER})")
    aliases = raw.get("aliases") or []
    if isinstance(aliases, str):
        aliases = [aliases]
    car = Car(
        id=car_id,
        make=str(raw["make"]),
        model=str(raw["model"]),
        year=_int_or_none(raw.get("year"), "year", car_id),
        car_class=cls,
        pi=_int_or_none(raw.get("pi"), "pi", car_id),
        aliases=[str(a) for a in aliases],
        verified=bool(raw.get("verified", False)),
        type=raw.get("type") or None,
        extra={k: v for k, v in raw.items() if k not in KNOWN_KEYS},
    )
    return build_index(car)


def load_cars(path: Path | str | None = None) -> tuple[list[Car], dict]:
    """Return (cars, metadata). Raises DataError with a readable message."""
    path = Path(path) if path else default_data_path()
    try:
        doc = json.loads(Path(path).read_text(encoding="utf-8"))
    except FileNotFoundError:
        raise DataError(f"car list not found: {path}")
    except json.JSONDecodeError as e:
        raise DataError(f"{path} is not valid JSON: {e}")
    if isinstance(doc, list):  # tolerate a bare list of cars
        doc = {"cars": doc}
    version = doc.get("schema_version", 1)
    if version != 1:
        raise DataError(f"{path}: schema_version {version} is not supported (expected 1)")
    cars = [parse_car(c) for c in doc.get("cars", [])]
    seen: set[str] = set()
    for c in cars:
        if c.id in seen:
            raise DataError(f"duplicate car id {c.id!r}")
        seen.add(c.id)
    meta = {k: v for k, v in doc.items() if k != "cars"}
    meta["path"] = str(path)
    return cars, meta
