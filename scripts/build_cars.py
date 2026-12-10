#!/usr/bin/env python3
"""Build data/cars.json from the official FH6 car list snapshot.

Input:  data/fh6_official_snapshot.tsv  (copied from the table at https://forza.net/fh6cars)
        columns: Make, Car Name, Car Type, "PI Class", Country, Collection, Add-Ons
Output: data/cars.json

Run: python3 scripts/build_cars.py
"""
import json
import re
import sys
import unicodedata
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "data" / "fh6_official_snapshot.tsv"
OUT = ROOT / "data" / "cars.json"
SNAPSHOT_DATE = "2026-12-04"  # used when the TSV has no "# source:" header line
PAGE_NOTE = ("Updated November 2026 (upcoming Series 8 and 9 seasonal rewards and Car Pass cars)")

CLASS_BANDS = [("D", 400), ("C", 500), ("B", 600), ("A", 700),
               ("S1", 800), ("S2", 900), ("R", 998), ("X", 999)]

# Known typos in the official table, fixed here and noted on the car.
TYPE_FIXES = {"Electic Domestics": "Eclectic Domestics"}
NAME_FIXES = {
    "1989 Porsche #65 Rothsport Racing 911 'Desert Flyer":
        "1989 Porsche #65 Rothsport Racing 911 'Desert Flyer'",
}

# Hand-curated search nicknames (common community names / chassis codes).
# These are NOT from the official list; they only help type-to-search.
ALIASES = {
    "1971-nissan-skyline-2000gt-r": ["hakosuka"],
    "1973-nissan-skyline-h-t-2000gt-r": ["kenmeri"],
    "1992-nissan-skyline-gt-r": ["r32", "godzilla"],
    "1997-nissan-skyline-gt-r-v-spec": ["r33"],
    "1998-nissan-skyline-gt-r-40th-anniversary": ["r33"],
    "2000-nissan-skyline-gt-r-v-spec-ii": ["r34"],
    "1990-nissan-12-skyline-gt-r-bnr32-gr-a-jtc": ["r32", "bnr32"],
    "2012-nissan-gt-r-black-edition-r35": ["r35", "godzilla"],
    "2017-nissan-gt-r-r35": ["r35", "godzilla"],
    "2020-nissan-gt-r-nismo-r35": ["r35", "godzilla"],
    "2024-nissan-gt-r-nismo": ["r35", "godzilla"],
    "1989-nissan-silvia-k-s": ["s13"],
    "1994-nissan-silvia-k-s": ["s14"],
    "1998-nissan-silvia-k-s-aero": ["s14", "kouki"],
    "2002-nissan-silvia-spec-r": ["s15"],
    "1993-nissan-240sx": ["s13", "180sx"],
    "2003-nissan-fairlady-z": ["350z", "z33"],
    "1994-nissan-fairlady-z-version-s-twin-turbo": ["300zx", "z32"],
    "1969-nissan-fairlady-z-432": ["s30"],
    "1998-toyota-supra-rz": ["mk4", "mkiv", "a80"],
    "1992-toyota-supra-2-0-gt": ["mk3", "a70"],
    "2020-toyota-gr-supra": ["mk5", "a90"],
    "1985-toyota-sprinter-trueno-gt-apex": ["ae86", "hachiroku", "initial d"],
    "1985-toyota-sprinter-trueno-gt-apex-forza-edition": ["ae86", "hachiroku"],
    "2013-toyota-86": ["gt86", "ft86", "zn6"],
    "2022-toyota-gr86": ["zn8"],
    "1992-mazda-rx-7-type-r": ["fd", "fd3s"],
    "1990-mazda-savanna-rx-7": ["fc", "fc3s"],
    "1985-mazda-rx-7-gsl-se": ["fb"],
    "1994-mazda-mx-5-miata": ["na", "miata", "roadster"],
    "1992-honda-nsx-r": ["na1", "nsx"],
    "2005-honda-nsx-r": ["na2", "nsx"],
    "1997-honda-civic-type-r": ["ek9"],
    "2004-honda-civic-type-r": ["ep3"],
    "2008-honda-civic-type-r-fd2": ["fd2"],
    "2015-honda-civic-type-r": ["fk2"],
    "2018-honda-civic-type-r": ["fk8"],
    "2023-honda-civic-type-r": ["fl5"],
    "2003-honda-s2000": ["ap1", "ap2"],
    "1995-mitsubishi-lancer-evolution-iii-gsr": ["evo 3", "evo iii"],
    "2001-mitsubishi-lancer-evolution-vi-gsr-tm-edition": ["evo 6", "tommi makinen"],
    "2004-mitsubishi-lancer-evolution-viii-mr": ["evo 8"],
    "2004-mitsubishi-lancer-evolution-viii-mr-welcome-pack": ["evo 8"],
    "2006-mitsubishi-lancer-evolution-ix-mr": ["evo 9"],
    "2008-mitsubishi-lancer-evolution-x-gsr": ["evo 10", "evo x"],
    "1998-subaru-impreza-22b-sti-version": ["22b", "gc8"],
    "2004-subaru-impreza-wrx-sti": ["blobeye", "gd"],
    "2005-subaru-impreza-wrx-sti": ["hawkeye", "gd"],
    "1987-ferrari-f40": ["f40"],
    "1992-ferrari-512-tr": ["testarossa"],
    "1984-ferrari-288-gto": ["gto"],
    "1962-ferrari-250-gto": ["gto"],
    "2005-ferrari-fxx": ["fxx"],
    "2014-ferrari-fxx-k": ["fxxk"],
    "2018-ferrari-fxx-k-evo": ["fxxk evo"],
    "2018-ferrari-fxx-k-evo-welcome-pack": ["fxxk evo"],
    "2013-lamborghini-veneno": ["veneno"],
    "1966-ford-2-gt40-mk-ii": ["gt40", "le mans"],
    "1993-jaguar-xj220": ["xj220"],
    "1997-mclaren-f1-gt": ["longtail"],
    "2021-mclaren-765lt-coupe": ["longtail", "lt"],
    "1991-mazda-55-mazda-787b": ["787b", "le mans", "rotary"],
    "2002-ferrari-enzo-ferrari": ["enzo"],
    "2013-ferrari-laferrari": ["laf"],
    "1993-mclaren-f1": ["f1"],
    "2021-mercedes-amg-mercedes-amg-one": ["amg one", "project one"],
    "2554-amg-transport-dynamics-m12s-warthog-cst": ["warthog", "halo"],
    "1982-delorean-dmc-12": ["back to the future", "bttf"],
    "2014-volkswagen-golf-r": ["mk7"],
    "2021-volkswagen-golf-r": ["mk8"],
    "2022-volkswagen-golf-r": ["mk8"],
    "1983-volkswagen-golf-gti": ["mk1"],
    "1992-volkswagen-golf-gti-16v-mk2": ["mk2"],
    "1963-volkswagen-beetle": ["bug"],
    "1988-bmw-m3": ["e30"],
    "1997-bmw-m3": ["e36"],
    "2005-bmw-m3": ["e46"],
    "2008-bmw-m3": ["e92"],
    "2014-bmw-m4-coupe": ["f82"],
    "2021-bmw-m4-competition-coupe": ["g82"],
    "2025-bmw-m4-cs": ["g82"],
    "1995-bmw-m5": ["e34"],
    "2003-bmw-m5": ["e39"],
    "2009-bmw-m5": ["e60"],
    "2012-bmw-m5": ["f10"],
    "2022-bmw-m5-cs": ["f90"],
    "2020-bmw-m2-competition-coupe": ["f87"],
    "2023-bmw-m2": ["g87"],
    "2015-dodge-challenger-srt-hellcat": ["hellcat"],
    "2015-dodge-charger-srt-hellcat": ["hellcat"],
    "2018-dodge-challenger-srt-demon": ["demon"],
    "2023-dodge-challenger-srt-demon-170": ["demon"],
    "2022-ford-supervan-4": ["supervan"],
    "1994-ford-supervan-3": ["supervan"],
    "2014-porsche-918-spyder": ["918"],
    "2003-porsche-carrera-gt": ["cgt"],
    # Series 8 "Horizon Holidays" cars (Dec 2026)
    "1996-nissan-nismo-400r": ["r33", "bcnr33"],
    "1986-mazda-trmnl-racing-rx-7": ["fc", "fc3s", "terminal"],
    "1993-mazda-trmnl-racing-rx-7": ["fd", "fd3s", "terminal"],
    "1971-datsun-46-v-sport-1600-wtac": ["510", "bluebird"],
    "2005-subaru-forester-sti-version": ["sg9"],
}


# Short names people type for a make. NOT written per car: the overlay applies
# make nicknames itself. Kept here as a reference list for the overlay.
MAKE_ALIASES = {
    "Volkswagen": ["vw", "dub"],
    "Mercedes-Benz": ["merc", "benz", "mb", "mercedes"],
    "Mercedes-AMG": ["merc", "benz", "amg", "mercedes"],
    "Lamborghini": ["lambo"],
    "Chevrolet": ["chevy"],
    "BMW": ["bimmer", "beemer"],
    "Aston Martin": ["aston"],
    "Alfa Romeo": ["alfa"],
    "Mitsubishi": ["mitsu"],
    "Koenigsegg": ["koni", "egg"],
    "McLaren": ["macca", "mclaren"],
    "Subaru": ["subie", "scooby"],
    "Cadillac": ["caddy"],
    "Toyota": ["yota"],
    "GR": ["toyota", "gazoo racing"],
    "Gordon Murray Automotive": ["gma", "gordon murray"],
    "Formula Drift": ["fd", "formula d"],
    "AMG Transport Dynamics": ["halo", "unsc"],
    "Austin-Healey": ["healey"],
    "Land Rover": ["range rover", "landie"],
    "Citroën": ["citroen"],
    "De Tomaso": ["detomaso"],
    "DeLorean": ["delorean"],
    "HSV": ["holden"],
    "Holden": ["hsv"],
    "SRT": ["dodge", "viper"],
    "Shelby": ["ford"],
    "Ram": ["dodge ram"],
    "Hennessey": ["hpe"],
    "SIERRA Cars": ["sierra"],
    "RJ Anderson": ["rja"],
    "Casey Currie Motorsports": ["ccm"],
    "Funco Motorsports": ["funco"],
}

# Nicknames added to any car whose model contains the key (case-insensitive).
MODEL_ALIASES = {
    "corvette": ["vette"],
    "mustang": ["stang", "pony"],
    "barracuda": ["cuda"],
    "lancer evolution": ["evo", "lancer evo"],
    "impreza": ["rex"],
    "wrx sti": ["sti", "scooby"],
    "civic type r": ["ctr"],
    "integra type r": ["itr", "dc2"],
    "golf gti": ["gti"],
    "golf r": ["golf r"],
    "forza edition": ["fe"],
    "welcome pack": ["wp"],
    "wtac": ["time attack", "world time attack"],
    "time attack": ["ta"],
    "skyline gt-r": ["godzilla"],
    "fairlady z": ["z"],
    "land cruiser": ["lc", "landcruiser"],
    "range rover": ["rr", "rangie"],
    "huracán": ["hura"],
    "murciélago": ["murci"],
    "aventador": ["avent", "svj"],
    "countach": ["countach"],
    "sesto elemento": ["sesto"],
    "hellcat": ["hellcat"],
    "trackhawk": ["trackhawk"],
    "challenger": ["chally"],
    "charger": ["charger"],
    "viper": ["viper", "snake"],
    "camaro": ["camaro", "maro"],
    "chevelle": ["chevelle", "ss454"],
    "trophy truck": ["tt"],
    "supervan": ["supervan"],
    "veloster": ["veloster"],
    "rs e-tron gt": ["etron"],
    "s-cargo": ["snail"],
    "ioniq 5 n": ["ioniq"],
    "mx-5": ["miata", "roadster"],
    "warthog": ["warthog", "halo"],
    "giulia quadrifoglio": ["qv"],
    "quadrifoglio": ["qv"],
    "ariel atom": ["atom"],
    "f-150": ["ford truck"],
    "raptor": ["raptor"],
    "cosworth": ["cossie"],
    "escort": ["escort"],
    "delta": ["delta", "deltona"],
    "stratos": ["stratos"],
    "205 turbo 16": ["t16"],
    "sport quattro": ["quattro"],
    "speedtail": ["speedtail"],
    "senna": ["senna"],
    "mercedes-amg one": ["amg one", "one", "project one"],
    "gt black series": ["gtbs", "black series"],
    "911 gt3 rs": ["gt3rs"],
    "911 gt2 rs": ["gt2rs"],
    "718 cayman gt4 rs": ["gt4rs"],
    "918 spyder": ["918"],
    "carrera gt": ["cgt"],
    "venom": ["venom"],
    "sprinter trueno": ["trueno", "ae86"],
    "nismo": ["nismo"],
    "prius": ["prius"],
}


def deaccent(s: str) -> str:
    return unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode()


def derived_aliases(make: str, model: str) -> list:
    """Hand-picked model nicknames that apply to every car whose model contains a phrase.

    Make nicknames (lambo, vw, chevy...), initials, punctuation-free and accent-free
    forms are handled by the overlay at search time, so they are not stored per car.
    """
    out = []
    low = model.lower()
    for key, vals in MODEL_ALIASES.items():
        if key in low:
            out += vals
    return out


def slugify(s: str) -> str:
    s = unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode()
    s = s.lower().replace("&", " and ")
    return re.sub(r"[^a-z0-9]+", "-", s).strip("-")


def merge_aliases(aliases: list, make: str, model: str, year) -> list:
    """Lowercase, dedupe, and drop aliases that are just the make or a whole word already in the name."""
    name_words = set(deaccent(f"{make} {model}").lower().split())
    seen, out = set(), []
    for a in aliases:
        a = a.strip().lower()
        if not a or a in seen or a in name_words or a == deaccent(make).lower():
            continue
        seen.add(a)
        out.append(a)
    return out


def band(pi: int) -> str:
    for cls, hi in CLASS_BANDS:
        if pi <= hi:
            return cls
    return "X"


def main() -> None:
    cars, seen = [], Counter()
    snapshot_date, page_note = SNAPSHOT_DATE, PAGE_NOTE
    for line in SRC.read_text(encoding="utf-8").splitlines():
        if line.startswith("#"):
            # "# source: <url> | read: <date> | page: <Updated ... note>" from fetch_official.py
            meta = dict(part.strip().split(": ", 1) for part in line[1:].split(" | ") if ": " in part)
            snapshot_date = meta.get("read", snapshot_date)
            page_note = meta.get("page") or page_note
            continue
        if not line.strip():
            continue
        make, name, ctype, pi_class, country, collection, addon = (line.split("\t") + [""] * 7)[:7]
        notes = []
        if name in NAME_FIXES:
            name = NAME_FIXES[name]
            notes.append("Name typo fixed (missing closing quote in official list).")
        if ctype in TYPE_FIXES:
            notes.append(f"Type typo fixed (official list says '{ctype}').")
            ctype = TYPE_FIXES[ctype]

        m = re.match(r"(\d{4}) (.*)$", name)
        year = int(m.group(1)) if m else None
        rest = m.group(2) if m else name
        model = rest[len(make):].strip() if rest.startswith(make) else rest

        pi_s, cls = pi_class.split()
        pi = int(pi_s)
        verified = True
        if band(pi) != cls:
            notes.append(f"Official list shows PI {pi} with class {cls}, but PI {pi} is class {band(pi)}. One of the two is wrong.")
            verified = False

        cid = slugify(f"{year} {make} {model}" if year else f"{make} {model}")
        seen[cid] += 1
        if seen[cid] > 1:
            cid = f"{cid}-{seen[cid]}"

        obtain = [o.strip() for o in collection.split(",") if o.strip()]
        entry = {
            "id": cid,
            "year": year,
            "make": make,
            "model": model,
            "class": cls,
            "pi": pi,
            "aliases": merge_aliases(ALIASES.get(cid, []) + derived_aliases(make, model), make, model, year),
            "verified": verified,
            "source": "forza-official",
            "type": ctype,
            "country": country,
            "obtain": obtain,
            "addon": addon or None,
            "dlc": "Autoshow DLC" in obtain,
            "price_cr": None,
            "display_name": f"{year} {make} {model}" if year else f"{make} {model}",
        }
        if notes:
            entry["notes"] = " ".join(notes)
        cars.append(entry)

    unknown = set(ALIASES) - {c["id"] for c in cars}
    if unknown:
        # A car left the official list or was renamed. Warn rather than fail, so the
        # scheduled update still opens its pull request; tidy ALIASES there.
        print(f"Warning: alias keys with no matching car: {sorted(unknown)}", file=sys.stderr)

    data = {
        "schema_version": 1,
        "game": "Forza Horizon 6",
        "updated": snapshot_date,
        "sources": [
            {
                "id": "forza-official",
                "url": "https://forza.net/fh6cars",
                "note": f"Official Playground/Forza car list table, '{page_note}'. {len(cars)} rows, read on "
                        f"{snapshot_date}. Gives make, name "
                        "(with year), type, PI + class, country, collection methods and add-on pack. It mixes released "
                        "and announced-but-upcoming cars without marking which is which. No prices.",
            }
        ],
        "cars": cars,
    }
    OUT.write_text(json.dumps(data, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
    print(f"Wrote {len(cars)} cars to {OUT.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
