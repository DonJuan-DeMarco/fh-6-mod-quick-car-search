"""Write expected search rankings from the Python app, for the C++ port's test.

Run from the repo root:  python dllmod/tests/make_expected.py
"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from quicksearch.data import load_cars  # noqa: E402
from quicksearch.search import search  # noqa: E402

QUERIES = [
    "lambo", "godzilla", "r34", "vette", "tra", "gtr", "gt-r", "huracan", "huracán",
    "911 gt3", "ferrari f4", "supra", "kngsg", "snna", "fgt", "amg", "rx7", "ae86",
    "hachiroku", "porsche c:a", "c:s1", "class:x", "pi>800", "pi<=300", "y<1970",
    "year>2023 ford", "merc", "vw", "chevy camaro", "mini", "evo", "scooby", "2019",
    "senna", "a", "m", "bmw m3", "aston", "rr", "fix it", "zzzz", "pi>abc", "c:", "ctr",
]

def main():
    cars, _ = load_cars(ROOT / "data" / "cars.json")
    out = {q: [c.id for c in search(cars, q, limit=50)] for q in QUERIES}
    path = Path(__file__).with_name("expected_rankings.json")
    path.write_text(json.dumps(out, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"wrote {path} ({len(out)} queries)")

if __name__ == "__main__":
    main()
