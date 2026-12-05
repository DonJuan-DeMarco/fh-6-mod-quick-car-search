"""Expected results from the Python jump logic, for the C++ port's test.

Run from the repo root:  python dllmod/tests/make_jump_expected.py
Covers the two OCR fixtures (cards, tabs, tab actions) and the simulated car
list from tests/test_jump.py (FakeGame).
"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from quicksearch.jump import Card, card_matches, find_cards, find_tabs, jump_to, tab_action  # noqa: E402
from quicksearch.ocr import Line, Word, group_lines  # noqa: E402
from tests.test_jump import FakeGame, MenuGame, car, many_brands  # noqa: E402

MAKES = ["Acura", "Alfa Romeo", "Abarth", "BMW", "AMG Transport Dynamics", "Aston Martin",
         "Zenvo", "Audi", "Ford", "Toyota", "Lamborghini"]


def fixture(lines, w, h):
    cards = find_cards(lines, w, h)
    tabs = find_tabs(lines, w, h)
    order = sorted({m.upper() for m in MAKES})
    acts = {}
    for m in MAKES:
        a = tab_action(tabs, m, w, h)
        b = tab_action(tabs, m, w, h, order)
        acts[m] = [list(a) if a else None, list(b) if b else None]
    return {
        "lines": [[ln.text, ln.x, ln.y, ln.w, ln.h] for ln in lines],
        "cards": [[c.title, c.year, c.brand, c.x, c.y] for c in cards],
        "tabs": [[t.text, t.x, t.y] for t in tabs],
        "order": order,
        "actions": acts,
    }


def sims():
    mk = [("Abarth", 3), ("Acura", 2), ("Alfa Romeo", 9), ("Audi", 2), ("BMW", 20),
          ("Cadillac", 2), ("Dodge", 3), ("Ferrari", 4), ("Ford", 4), ("Honda", 3),
          ("Jaguar", 2), ("Lexus", 2), ("Mazda", 3), ("Nissan", 5), ("Porsche", 4),
          ("Subaru", 2), ("Toyota", 4)]
    cars = [car(2020 - i, m, f"Model {i}") for m, n in mk for i in range(n)]
    brands = sorted({c.make.upper() for c in cars})
    cases = []
    targets = [(2020, "Abarth", "Model 0"), (2001, "BMW", "Model 19"), (2017, "Toyota", "Model 3"),
               (1999, "BMW", "Z9"), (2000, "Ferrari", "F50"), (2016, "Nissan", "Model 4"),
               (2019, "Acura", "Model 1"), (2012, "Alfa Romeo", "Model 8")]
    for start in [0, brands.index("TOYOTA"), brands.index("BMW"), brands.index("ALFA ROMEO")]:
        for use_order, sort in ((False, "year"), (True, "year"), (True, "name")):
            for y, m, mo in targets:
                g = FakeGame(cars, start=start, sort=sort)
                ok, msg = jump_to(car(y, m, mo), g, order=brands if use_order else None)
                cases.append({"start": start, "order": use_order, "sort": sort, "target": [y, m, mo],
                              "ok": ok, "msg": msg,
                              "clicked": list(g.clicked) if g.clicked else None, "keys": [list(k) for k in g.keys],
                              "tab_clicks": g.tab_clicks, "reads": g.reads})
    return {"makes": mk, "cases": cases}


# OCR'd card titles against real names (confusable letters, spacing, truncation).
MATCHES = [("18", 2015, "BMW", 2015, "BMW", "i8"), ("IX XDRlVE50", 2022, "BMW", 2022, "BMW", "iX xDrive50"),
           ("850CSl", 1995, "BMW", 1995, "BMW", "850CSi"), ("M3", 2005, "BMW", 2005, "BMW", "M5"),
           ("M3", 2005, "BMW", 2005, "BMW", "M3"), ("M3", 2008, "BMW", 2005, "BMW", "M3"),
           ("GTR", 2017, "MERCEDES-AMG", 2017, "Mercedes-AMG", "GT R"),
           ("GTS", 2015, "MERCEDES-AMG", 2017, "Mercedes-AMG", "GT R"),
           ("GT 63 4MATlC+", 2024, "MERCEDES-AMG", 2024, "Mercedes-AMG", "GT 63 4Matic+"),
           ("GT BLACK SERIES 'WEL...", 2020, "MERCEDES-AMG", 2020, "Mercedes-AMG", "GT Black Series Welcome Pack"),
           ("u ROADSTER", 2019, "BMW", 2019, "BMW", "Z4 Roadster"), ("SRT-IO", 2008, "DODGE", 2008, "Dodge", "Viper SRT-10 ACR"),
           ("MЗ", 2005, "BMW", 2005, "BMW", "M3")]


def menu_sims():
    """The game's own Sort (X) / Jump (Backspace) menus (MenuGame)."""
    cars = many_brands()
    last = len(MenuGame(cars)._cols()) - 4
    by_make = {}
    for c in cars:
        by_make.setdefault(c.make, []).append(c)
    targets = [by_make["Abarth"][1], by_make["Mercedes-AMG"][3], by_make["Hennessey"][1], by_make["Lucid"][1],
               by_make["AMG Transport Dynamics"][0], min(cars, key=lambda c: c.year), car(1999, "Lotus", "Nope"),
               car(1999, "Zenvo", "TS1")]
    cases = []
    for sort in ("manufacturer", "year", "class"):
        for col0 in (0, last):
            for t in targets:
                g = MenuGame(cars, sort=sort, col0=col0)
                ok, msg = jump_to(t, g)
                cases.append({"sort": sort, "col0": col0, "target": [t.year, t.make, t.model], "ok": ok, "msg": msg,
                              "clicked": list(g.clicked) if g.clicked else None,
                              "keys": [list(k) for k in g.keys], "reads": g.reads, "final_sort": g.sort})
    return {"cases": cases}


def matches():
    return [[t, y, b, cy, m, mo, card_matches(Card(t, y, b, 0, 0), car(cy, m, mo))] for t, y, b, cy, m, mo in MATCHES]


def main():
    fix = ROOT / "tests"
    d = json.loads((fix / "fixtures_mycars_words.json").read_text())
    words_lines = group_lines([Word(*x) for x in d["words"]])
    w1, h1 = d["size"]
    d2 = json.loads((fix / "fixtures_mycars_winocr_lines.json").read_text())
    w2, h2 = d2["size"]
    out = {
        "words_fixture": {"size": [w1, h1], "words": d["words"], **fixture(words_lines, w1, h1)},
        "winocr_fixture": {"size": [w2, h2], **fixture([Line(*x) for x in d2["lines"]], w2, h2)},
        "simulation": sims(),
        "matches": matches(),
        "menus": menu_sims(),
    }
    path = Path(__file__).with_name("expected_jump.json")
    path.write_text(json.dumps(out, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"wrote {path}")


if __name__ == "__main__":
    main()
