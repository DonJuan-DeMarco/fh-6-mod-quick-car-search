#!/usr/bin/env python3
"""Helpers for the in-game DLL's car-list releases (used by dll-car-list-sync.yml).

  python3 scripts/dll_release.py bump CMakeLists.txt LAST_RELEASED_VERSION
      Prints the version the next DLL release should have. When QS_VERSION_BASE
      in CMakeLists.txt still equals the last released version, raises the
      patch number (0.2.0 -> 0.2.1) and writes it back. When it is already
      ahead (bumped but not released yet), leaves it as it is.

  python3 scripts/dll_release.py notes OLD_cars.json NEW_cars.json VERSION
      Prints player-facing release notes (Markdown) for the car list changes
      between the last release and this one: new cars, new nicknames, changes.
      Exits 1 when nothing a player would notice changed.
"""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from car_changes import load  # noqa: E402

VERSION_RE = re.compile(r'(set\(QS_VERSION_BASE ")(\d+)\.(\d+)\.(\d+)("\))')


def parse(v):
    return tuple(int(x) for x in v.strip().lstrip("v").split("."))


def bump(cmake_path, last_released):
    path = Path(cmake_path)
    text = path.read_text(encoding="utf-8")
    m = VERSION_RE.search(text)
    if not m:
        raise SystemExit(f"QS_VERSION_BASE not found in {path}")
    current = (int(m[2]), int(m[3]), int(m[4]))
    if current <= parse(last_released):
        major, minor, patch = parse(last_released)
        current = (major, minor, patch + 1)
        text = VERSION_RE.sub(lambda mm: f"{mm[1]}{current[0]}.{current[1]}.{current[2]}{mm[5]}", text, count=1)
        path.write_text(text, encoding="utf-8")
    return ".".join(map(str, current))


def notes(old, new, version):
    added = [new[i] for i in new if i not in old]
    removed = [old[i] for i in old if i not in new]
    nicks = []
    for i, c in new.items():
        if i in old:
            extra = [a for a in c.get("aliases") or [] if a not in (old[i].get("aliases") or [])]
            if extra:
                nicks.append((c, extra))
    changed = [c for i, c in new.items() if i in old and
               (c.get("class"), c.get("pi")) != (old[i].get("class"), old[i].get("pi"))]
    if not (added or removed or nicks or changed):
        return ""

    out = [f"## FH6 Quick Search: in-game version {version}", ""]
    if added:
        out.append("Car list update: the search now knows this week's new cars.")
    else:
        out.append("Car list update: more cars can be found by their common nicknames.")
    if added:
        out += ["", f"### New cars ({len(added)})"]
        for c in added:
            nick = ", ".join(c.get("aliases") or [])
            out.append(f"- **{c['display_name']}** ({c['class']} {c['pi']})" + (f": also found as {nick}" if nick else ""))
    if nicks:
        out += ["", "### New nicknames"]
        for c, extra in nicks:
            out.append(f"- {c['display_name']}: " + ", ".join(extra))
    if changed:
        out += ["", "### Updated class / PI"]
        for c in changed:
            o = old[c["id"]]
            out.append(f"- {c['display_name']}: {o['class']} {o['pi']} → {c['class']} {c['pi']}")
    if removed:
        out += ["", "### Removed (no longer on the official list)"]
        out += [f"- {c['display_name']}" for c in removed]
    out += [
        "", f"{len(new)} cars in total. The mod itself is unchanged.",
        "", "### Update",
        "Replace `quicksearch\\cars.json` with the one from the zip, or extract the whole zip over "
        "your install again (your `config.json` and `thumbs` are kept). New install: see `INSTALL.txt`.",
    ]
    return "\n".join(out) + "\n"


def main(argv):
    if len(argv) == 4 and argv[1] == "bump":
        print(bump(argv[2], argv[3]))
        return 0
    if len(argv) == 5 and argv[1] == "notes":
        text = notes(load(argv[2]), load(argv[3]), argv[4])
        if not text:
            return 1
        sys.stdout.write(text)
        return 0
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
