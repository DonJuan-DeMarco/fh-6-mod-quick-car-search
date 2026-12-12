# FH6 car dataset

`cars.json` lists every car on the official Forza Horizon 6 car list (681 cars as of 2026-12-04). The search overlay loads it directly.

Rebuild it with `python3 scripts/build_cars.py`. The build reads `fh6_official_snapshot.tsv`, a tab-separated copy of the table at <https://forza.net/fh6cars>.

## Updating the list when new cars come out

New cars arrive every week or two. The **update car list** workflow (`.github/workflows/update-cars.yml`) checks the official list every Friday and, when it has changed, opens a pull request named "Update car list". The pull request shows the new, removed and changed cars and which new cars have no nicknames yet. Nothing merges by itself: add nicknames, merge, and the **in-game DLL car list release** workflow (`.github/workflows/dll-car-list-sync.yml`) then opens a pull request into the in-game DLL's branch with the new list and the next patch version, and a draft release `dll-vX.Y.Z` with player-facing notes. Merge that pull request, then publish the draft so players get the new `cars.json`.

To update by hand (or when the workflow can't reach the site):

```
python3 scripts/fetch_official.py                    # download https://forza.net/fh6cars into the TSV
python3 scripts/fetch_official.py --html saved.html  # or use the page saved from a browser (Ctrl+S)
python3 scripts/build_cars.py                        # write cars.json
python3 scripts/car_changes.py old-cars.json data/cars.json   # optional: what changed
```

`fetch_official.py` writes nothing if it finds fewer than 600 cars, so a changed page layout can't wipe the list. The first line of the TSV records when it was read and the page's "Updated ..." note.

**How players get it.** `cars.json` ships inside each release zip (`quicksearch/cars.json` next to the in-game DLL, `data/cars.json` for the companion app), so a new release brings the new cars. Players who don't want to wait can copy the newer `data/cars.json` from GitHub over that file; the mod reads it at start-up. The mod does not download the list itself: a game mod that makes network requests is a bigger trust and anti-cheat question than a list that is a week behind.

## Format

```json
{
  "schema_version": 1,
  "game": "Forza Horizon 6",
  "updated": "2026-12-04",
  "sources": [{ "id": "forza-official", "url": "https://forza.net/fh6cars", "note": "..." }],
  "cars": [
    {
      "id": "2002-ferrari-enzo-ferrari",
      "year": 2002,
      "make": "Ferrari",
      "model": "Enzo Ferrari",
      "class": "S1",
      "pi": 755,
      "aliases": ["enzo"],
      "verified": true,
      "source": "forza-official",
      "type": "Retro Supercars",
      "country": "Italy",
      "obtain": ["Autoshow"],
      "addon": null,
      "dlc": false,
      "price_cr": null,
      "display_name": "2002 Ferrari Enzo Ferrari",
      "notes": "optional"
    }
  ]
}
```

| Field | Required | Meaning |
|---|---|---|
| `id` | yes | Unique lowercase slug of year, make and model. |
| `make`, `model` | yes | `model` is the official car name with the year and make removed. |
| `year` | no | Model year as an integer (the Halo Warthog is 2554). |
| `class` | no | `D`, `C`, `B`, `A`, `S1`, `S2`, `R` or `X`, as shown in the official list. |
| `pi` | no | Stock Performance Index, 100 to 999. |
| `aliases` | no | Extra lowercase search terms (see "Aliases" below). Not official data. |
| `verified` | no | `true` when the row is taken from the official list and is consistent. `false` when something is doubtful (see `notes`). |
| `source` | no | Key into `sources`. |
| `type` | no | In-game car type, such as `Hypercars` or `Retro Hot Hatch`. |
| `country` | no | Country as given in the official list. |
| `obtain` | no | How to get it: any of `Autoshow`, `Wheelspin`, `Seasonal`, `Collection Journal`, `Autoshow DLC`, `Treasure Cars`, `Loyalty`, `Aftermarket`. |
| `addon` | no | Paid or bonus pack for DLC cars: `Car Pass`, `Time Attack Car Pack`, `Welcome Pack`, `Italian Passion Car Pack`, `VIP`, `Partnership DLC`, `Preorder Bonus`. |
| `dlc` | no | `true` when `obtain` contains `Autoshow DLC`. |
| `price_cr` | no | Autoshow price in credits. Always `null` for now (see gaps). |
| `display_name` | no | Year, make and model as one string. |
| `notes` | no | Corrections or doubts about this row. |

Class bands used for the consistency check: D up to 400, C 401 to 500, B 501 to 600, A 601 to 700, S1 701 to 800, S2 801 to 900, R 901 to 998, X 999.

## Aliases

Like Dota 2's hero search (typing "tra" finds Drow Ranger through her other name, Traxex), the overlay should match a car on any of its aliases as well as its name. The `aliases` in this file are hand-picked, lowercase, and only include nicknames that are well known:

1. **Per-car nicknames and chassis codes** (`ALIASES` in `scripts/build_cars.py`): `r34`, `ae86`, `hakosuka`, `e30`, `fd3s`, `22b`, `testarossa`.
2. **Model nicknames** (`MODEL_ALIASES`), added when the model name contains a phrase: `vette` for Corvettes, `evo` for Lancer Evolutions, `godzilla` for Skyline GT-Rs, `ctr` for Civic Type R, `fe` for Forza Editions.

The overlay handles the rest when you search, so this file doesn't store them: make nicknames (`lambo`, `vw`, `chevy`, `merc`), initials, and forms with punctuation and accents removed (`rx7`, `gtr`, `huracan`). The build script keeps a reference list of make nicknames in `MAKE_ALIASES`. To add nicknames, edit the maps and run the script again.

## Sources

- **Official list, used:** <https://forza.net/fh6cars>, "Updated November 2026 (upcoming Series 8 and 9 seasonal rewards and Car Pass cars)". Every row in `cars.json` comes from this table.
- **Checked and not used:** <https://www.fh6guide.cc/guides/fh6-car-list-with-prices>. It has about 110 cars with prices, but its PI values disagree badly with the official list (for example Rimac Nevera PI 997 there and 913 officially, GR86 778 there and 556 officially) and it lists cars that are not on the official list (such as a Bugatti Chiron Super Sport). It was not used for any field.
- Other community lists exist (forzahorizonhub.com/cars, fh6wiki.com, fh6.kkb.ai, forzahorizoncar.com) but they were not cross-checked.

## Gaps and guesses

- **Prices:** no reliable public source found, so `price_cr` is `null` everywhere.
- **Released or upcoming:** the official list includes announced Series 8 and 9 reward and Car Pass cars and does not mark them, so a few `Seasonal` and `Car Pass` cars may not be in the game yet.
- **Official-list errors fixed or flagged:**
  - 1986 Mazda TRMNL Racing RX-7 shows PI 624 with class D. One of the two is wrong, so the row is `verified: false`.
  - 1970 Honda N600 type was spelled "Electic Domestics" and is fixed to "Eclectic Domestics".
  - 1989 Porsche #65 Rothsport Racing 911 'Desert Flyer' was missing its closing quote.
- **Odd but kept as published:** Lexus is listed with country USA. The 2025 GR GT (Prototype) has make `GR`. The AMG ONE is "Mercedes-AMG Mercedes-AMG ONE".
- **Aliases** are not official data. See below for how they are made. 215 of 681 cars have at least one.
- **Not included:** drivetrain, power, weight and upgrade data.
