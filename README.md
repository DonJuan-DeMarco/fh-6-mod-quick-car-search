# FH6 Quick Car Search

A small always-on-top search box for **Forza Horizon 6** on Windows. Press a hotkey, start typing, and the car list filters instantly, like the quick hero search in Dota 2. Each result shows the car's class, stock PI, year, make, model and in-game type.

![screenshot](docs/screenshot.png)

## What it is (and isn't)

This is a **companion app**, not a game mod. It runs as its own window and never touches the game:

- no DLL injection, no hooks into the game process
- no reading or writing of game memory or game files
- the only system call beyond a normal window is Windows' `RegisterHotKey`, the same thing any launcher or screenshot tool uses for a shortcut

So it should carry no anti-cheat risk, but that's our reasoning, not a statement from Playground Games. It can't control the game either: pressing Enter copies the car name to the clipboard, so you can paste it where the game allows typing, or just read it.

## Run it

**From a release build:** unzip and run `FH6QuickSearch.exe`. Every push builds one on GitHub Actions (download it under the *build* workflow's artifacts).

**From source** (Python 3.10+ from python.org, which includes Tkinter; no other packages needed):

```bat
pythonw run.pyw
```

**Build your own .exe:** run `build.bat`. The result lands in `dist\FH6QuickSearch\`.

### Over the game

The overlay shows on top of the game when FH6 runs in **Borderless** or **Windowed** display mode. In exclusive **Fullscreen**, Windows won't draw other windows over the game, so switch the display mode in FH6's video settings. (Expected behaviour, not yet tested against FH6 itself.)

## Use it

| Key | Does |
|---|---|
| `Ctrl+Shift+Space` | show / hide from anywhere (change it in `config.json`) |
| type | filter instantly |
| `↑` `↓` `PgUp` `PgDn`, mouse wheel | move the selection |
| `Enter` / double-click | copy "Make Model" to the clipboard (then hide) |
| `Esc` | clear the search; press again to hide |
| `Ctrl+Q` | quit |
| drag the header or footer | move the window |

### Search tricks

- Words can be partial and in any order: `911 gt3`, `ferrari f4`, `supra`.
- Punctuation and accents don't matter: `gtr` finds GT-R, `huracan` finds Huracán.
- Nicknames work where the data has them: `r34`, `ae86`.
- Typos and skipped letters still work when nothing matches exactly: `kngsg` finds Koenigsegg.
- Filters: `c:s1` or `class:a` (class), `pi>800`, `pi<=600`, `y<1990`, `year>2015`. Mix them with words: `porsche c:a`.

Unverified rows from the data file are shown dimmed with "(unverified)".

## Settings

Copy `config.example.json` to `config.json` next to the app and edit it. All keys are optional.

| Key | Default | Meaning |
|---|---|---|
| `hotkey` | `ctrl+shift+space` | Modifiers `ctrl`, `alt`, `shift`, `win` plus a letter, digit, `F1`–`F24`, `space`, `insert`, `home`, `end`, `pageup`, `pagedown`, `pause`, `` ` `` |
| `opacity` | `0.94` | 0.3 to 1.0 |
| `max_results` | `40` | |
| `width`, `rows` | `640`, `12` | window size |
| `top_offset` | `80` | pixels from the top of the screen |
| `hide_after_copy` | `true` | hide after Enter |
| `start_hidden` | `false` | start in the background, waiting for the hotkey |
| `data_file` | `null` | path to another car list |

## Car data

The app reads `data/cars.json` (format below). If that file is missing it falls back to `data/sample-cars.json`, a small hand-written placeholder whose values are guesses, and says so in the status bar. You can also point at any file with the `FH6QS_DATA` environment variable or `data_file` setting.

```json
{
  "schema_version": 1,
  "game": "Forza Horizon 6",
  "updated": "2026-12-04",
  "sources": [{ "id": "key", "url": "https://...", "note": "..." }],
  "cars": [
    { "id": "1998-toyota-supra-rz", "year": 1998, "make": "Toyota", "model": "Supra RZ",
      "class": "B", "pi": 529, "aliases": ["mk4"], "verified": true, "type": "Retro Sports Cars" }
  ]
}
```

Only `id`, `make` and `model` are required. `class` is one of `D C B A S1 S2 R X`, `pi` is the stock PI. Any extra keys are ignored by the app.

## Develop

```bash
python -m unittest -v                    # search, data and hotkey tests (no GUI needed)
FH6QS_DATA=path/to/cars.json python -m unittest -v   # also check a real data file
python -m quicksearch                    # run the app (any OS; the global hotkey is Windows-only)
```

Code layout: `quicksearch/search.py` (matching and ranking, no UI), `data.py` (loading and validation), `hotkey.py` (Win32 hotkey), `config.py`, `app.py` (Tkinter window).

## Not done yet / ideas

- Not yet tried on a real Windows PC with FH6 running; class badge colours are approximations.
- Tray icon, remember window position, start with Windows.
- Show more data fields (country, how to obtain, DLC pack) in a details line.
