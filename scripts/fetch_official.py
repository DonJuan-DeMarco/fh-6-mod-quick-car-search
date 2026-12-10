#!/usr/bin/env python3
"""Download the official FH6 car list and write data/fh6_official_snapshot.tsv.

The official list is the table at https://forza.net/fh6cars. This script reads
that table and writes one tab-separated row per car, in the column order
scripts/build_cars.py expects:

    Make, Car Name, Car Type, "PI Class", Country, Collection, Add-Ons

The first line of the TSV is a comment with the read date and the page's own
"Updated <Month> <Year>" note; build_cars.py puts both into cars.json.

Run:
    python3 scripts/fetch_official.py                 # download the page
    python3 scripts/fetch_official.py --html page.html  # use a page saved from a browser

Only the Python standard library is used, so the scheduled GitHub workflow
needs no installs. It exits non-zero, writing nothing, when the page can't be
read or doesn't look like the car list (too few rows, missing columns).
"""
import argparse
import datetime as dt
import re
import sys
import urllib.request
from html.parser import HTMLParser
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "data" / "fh6_official_snapshot.tsv"
URL = "https://forza.net/fh6cars"

# Header text on the official page -> our column. Matched case-insensitively
# on the start of the header, so small wording changes ("Car Class" vs
# "PI Class") still work.
COLUMNS = [
    ("make", ("make",)),
    ("name", ("car name", "name")),
    ("type", ("car type", "type")),
    ("pi_class", ("car class", "pi class", "class", "pi")),
    ("country", ("country",)),
    ("collection", ("collection",)),
    ("addon", ("add-on", "add on", "addon")),
]
MIN_ROWS = 600  # the list had 681 cars in Dec 2026; far fewer means a broken read


class TableParser(HTMLParser):
    """Collect every <table> as a list of rows of cell texts."""

    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.tables, self._stack = [], []
        self._row = self._cell = None

    def handle_starttag(self, tag, attrs):
        if tag == "table":
            self._stack.append([])
        elif not self._stack:
            return
        elif tag == "tr":
            self._row = []
        elif tag in ("td", "th") and self._row is not None:
            self._cell = []
        elif tag == "br" and self._cell is not None:
            self._cell.append(" ")

    def handle_endtag(self, tag):
        if not self._stack:
            return
        if tag in ("td", "th") and self._cell is not None and self._row is not None:
            self._row.append(" ".join("".join(self._cell).split()))
            self._cell = None
        elif tag == "tr" and self._row is not None:
            if self._row:
                self._stack[-1].append(self._row)
            self._row = None
        elif tag == "table":
            self.tables.append(self._stack.pop())

    def handle_data(self, data):
        if self._cell is not None:
            self._cell.append(data)


def column_map(header):
    """Map our columns to indexes in the page's header row, or None."""
    low = [h.strip().lower() for h in header]
    out = {}
    for key, names in COLUMNS:
        for i, h in enumerate(low):
            if i not in out.values() and any(h.startswith(n) for n in names):
                out[key] = i
                break
        else:
            if key != "addon":  # the add-on column is often blank; tolerate its absence
                return None
    return out


def extract(html: str):
    """Return (rows, page_note). rows are 7-item lists in TSV column order."""
    p = TableParser()
    p.feed(html)
    p.close()
    best = []
    for table in p.tables:
        if not table:
            continue
        cols = column_map(table[0])
        if cols is None:
            continue
        rows = []
        for r in table[1:]:
            if len(r) <= max(v for k, v in cols.items() if k != "addon"):
                continue
            cells = [r[cols[k]] if k in cols and cols[k] < len(r) else "" for k, _ in COLUMNS]
            if cells[0] and cells[1] and re.match(r"^\d{1,3} [A-Z0-9]+$", cells[3]):
                rows.append(cells)
        if len(rows) > len(best):
            best = rows
    text = " ".join(re.sub(r"<[^>]+>", " ", html).split())
    m = re.search(r"Updated (?:in )?[A-Z][a-z]+ \d{4}(?: \([^)]{0,200}\))?", text)
    return best, (m.group(0) if m else "")


def download(url: str) -> str:
    req = urllib.request.Request(url, headers={
        "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) fh6-car-list-updater",
        "Accept": "text/html,application/xhtml+xml",
        "Accept-Language": "en-US,en;q=0.9",
    })
    with urllib.request.urlopen(req, timeout=60) as r:
        return r.read().decode(r.headers.get_content_charset() or "utf-8", "replace")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--html", type=Path, help="read a saved copy of the page instead of downloading it")
    ap.add_argument("--out", type=Path, default=OUT)
    ap.add_argument("--min-rows", type=int, default=MIN_ROWS)
    args = ap.parse_args(argv)

    try:
        html = args.html.read_text(encoding="utf-8") if args.html else download(URL)
    except Exception as e:  # noqa: BLE001 - report any network/file error plainly
        print(f"Could not read the official car list: {e}", file=sys.stderr)
        return 2
    rows, note = extract(html)
    if len(rows) < args.min_rows:
        print(f"Found only {len(rows)} car rows (expected at least {args.min_rows}). "
              "The page layout may have changed, or it is now built by JavaScript. Nothing written.",
              file=sys.stderr)
        return 3

    today = dt.date.today().isoformat()
    lines = [f"# source: {URL} | read: {today} | page: {note}"]
    lines += ["\t".join(c.replace("\t", " ") for c in r) for r in rows]
    args.out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"Wrote {len(rows)} cars to {args.out} ({note or 'no update note found'})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
