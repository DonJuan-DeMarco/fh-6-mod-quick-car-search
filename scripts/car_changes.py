#!/usr/bin/env python3
"""Describe what changed between two cars.json files, as Markdown.

Used by the scheduled "update car list" workflow for its pull request text.

Run: python3 scripts/car_changes.py OLD_cars.json NEW_cars.json
Prints nothing and exits 1 when the car lists are the same.
"""
import json
import sys
from pathlib import Path

FIELDS = ("class", "pi", "type", "country", "obtain", "addon")


def load(path):
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    return {c["id"]: c for c in data["cars"]}


def fmt(v):
    return ", ".join(v) if isinstance(v, list) else ("none" if v in (None, "") else str(v))


def describe(old, new):
    added = [new[i] for i in new if i not in old]
    removed = [old[i] for i in old if i not in new]
    changed = []
    for i in new:
        if i in old:
            diffs = [f"{f} {fmt(old[i].get(f))} → {fmt(new[i].get(f))}"
                     for f in FIELDS if old[i].get(f) != new[i].get(f)]
            if diffs:
                changed.append((new[i], diffs))
    if not (added or removed or changed):
        return ""

    out = [f"{len(old)} → {len(new)} cars."]
    if added:
        out += ["", f"### New cars ({len(added)})", "",
                "| Car | Class | Type | How to get | Nicknames |", "|---|---|---|---|---|"]
        for c in added:
            how = fmt(c.get("obtain")) + (f" ({c['addon']})" if c.get("addon") else "")
            nick = ", ".join(c.get("aliases") or []) or "**none yet**"
            out.append(f"| {c['display_name']} | {c['class']} {c['pi']} | {c.get('type') or ''} | {how} | {nick} |")
        out += ["", "To give a new car nicknames (chassis codes, community names), add its id to "
                "`ALIASES` in `scripts/build_cars.py` and rerun the build. Ids: "
                + ", ".join(f"`{c['id']}`" for c in added)]
    if removed:
        out += ["", f"### Removed from the official list ({len(removed)})", ""]
        out += [f"- {c['display_name']}" for c in removed]
    if changed:
        out += ["", f"### Changed ({len(changed)})", ""]
        out += [f"- {c['display_name']}: " + "; ".join(d) for c, d in changed]
    return "\n".join(out) + "\n"


def main(argv):
    if len(argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    text = describe(load(argv[1]), load(argv[2]))
    if not text:
        return 1
    sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
