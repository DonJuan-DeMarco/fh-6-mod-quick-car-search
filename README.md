# FH6 Quick Car Search

Dota 2-style quick search for **Forza Horizon 6** on Windows. Tap **Caps Lock** on the car list, start typing, and big text appears in the middle of the screen with the matching cars under it, drawn over the game. Each result shows the class, stock PI, year and type. Nicknames and abbreviations work (`lambo`, `godzilla`, `r34`, `vette`, `tra`).

![in-game overlay](docs/overlay.png)

## What it is (and isn't)

This is a **companion app**, not a game mod. It never touches the game:

- no DLL injection, no hooks into the game process, no reading or writing of game memory or files
- it draws its own transparent, click-through window on top of the game (like an FPS counter)
- it listens to the keyboard with a standard Windows low-level keyboard hook (the same mechanism AutoHotkey uses), and only keeps keys while search mode is on
- it checks the title of the focused window to know whether FH6 is in front

So it should carry little anti-cheat risk, but that is our reasoning, not a statement from Playground Games.

**Jump to car:** pressing Enter on a result finds that car in the game's car list. The app takes a screenshot, reads the car cards and brand tabs with Windows' built-in text recognition, and then uses the game's own menus for you: it reads the sort from the hint bar ("Backspace Jump to ..."), opens the jump panel with Backspace and clicks the car's brand (or its decade when sorted by year), scrolls through that group with the arrow keys and clicks the car's card. When the list is sorted by something a card doesn't show (performance class, value, car type, country, recently added) it first switches the sort to Manufacturer with X. Screens without that hint fall back to clicking through the brand tabs. This is simulated mouse and keyboard input in a menu, like a macro; it never touches the game's memory. If the car isn't in the list (e.g. you don't own it) the app says so. The car's name is also copied to the clipboard. Turn it off with `"jump_on_enter": false`, or set `"jump_click": false` to only move the mouse over the card.

It can't grey out the other cars like Dota does: that would need code inside the game (ban risk).

Jump to car is built from FH6 "My Cars" screenshots at 2560x1440 (16:9). Other screens (Autoshow, Car Collection), sort orders or aspect ratios may need tuning; set `"save_debug_screens": true` and share the `debug` folder plus `quicksearch.log` if it misses.

## In-game version (prototype)

There is also an experimental **in-game** build: a `version.dll` you drop next to `forzahorizon6.exe` that draws the same search inside the game's frame (works in exclusive fullscreen). It loads code into the game, so it carries more ban risk than this app; read [dllmod/INSTALL.txt](dllmod/INSTALL.txt) first. Its releases are tagged `dll-v*`. Details: [dllmod/README.md](dllmod/README.md).

## Use it

1. Set FH6 to **Borderless** or **Windowed** display mode (Windows can't draw anything over exclusive Fullscreen).
2. Download `FH6QuickSearch-<version>-windows.zip` from the [Releases page](https://github.com/DonJuan-DeMarco/fh-6-mod-quick-car-search/releases), unzip it anywhere, and start `FH6QuickSearch.exe` (or run `pythonw run.pyw` from source). A note appears briefly at the bottom of the screen.
3. In the game, go to a car list and tap **Caps Lock**. A "SEARCH" pill shows that letters now go to the search.

| Key (in search mode) | Does |
|---|---|
| letters, digits, space, `-` | type; matches update instantly |
| `↑` `↓` `PgUp` `PgDn` | move the highlight |
| `Enter` | jump to the highlighted car in the game's list (see below) and leave search mode |
| `Backspace` | delete a letter |
| `Esc` | clear the text; again to leave search mode |
| `Caps Lock` | leave search mode; letters go back to the game |
| `Ctrl+Shift+Q` | quit the app (works any time) |

The text clears by itself after 4 idle seconds, like Dota. Search mode also switches off when you alt-tab away. Keys with Ctrl or Alt held, and keys the search doesn't use (F-keys, Tab, ...), always go to the game. Caps Lock itself doesn't turn on capitals while the app runs in FH6.

### Optional: switch on by itself on the car list

Set `"auto_search_on_car_list": true` in `config.json`, open a car list in FH6 and press **Ctrl+Shift+F8** once (repeat on the garage, autoshow and other car lists you use). The app saves a tiny thumbnail of that screen and turns search mode on whenever the screen looks like one of them, and off when you leave. This is a heuristic based on screenshots: if it misfires, tweak `screen_match_threshold` (lower = stricter) or delete the `calibration` folder.

### Other ways to run it

- `run.pyw --window`: the older always-on-top search box with its own hotkey (Ctrl+Shift+Space), handy on a second monitor ([screenshot](docs/screenshot.png)).
- `run.pyw --demo`: the overlay in a normal window, driven by that window's keyboard, to try it without the game.

**From source:** Python 3.10+ from python.org (includes Tkinter), plus `pip install -r requirements.txt` (Pillow and Windows OCR bindings).
**Build an .exe:** run `build.bat`; the result lands in `dist\FH6QuickSearch\`. GitHub Actions also builds one on every push (under the run's Artifacts). Publishing a GitHub Release builds the app and attaches the zip to that release automatically.

### Search tricks

- Words can be partial and in any order: `911 gt3`, `ferrari f4`, `supra`.
- Punctuation and accents don't matter: `gtr` finds GT-R, `huracan` finds Huracán.
- Nicknames: per-car ones from the data (`r34`, `ae86`, `godzilla`, `hachiroku`) and built-in make ones (`lambo`, `merc`, `vw`, `chevy`, `beemer`, `alfa`, `aston`).
- Typos and skipped letters still work when nothing matches exactly: `kngsg` finds Koenigsegg.
- Filters: `c:s1` or `class:a` (class), `pi>800`, `pi<=600`, `y<1990`, `year>2015`. Mix them with words: `porsche c:a`.

## Settings

Copy `config.example.json` to `config.json` next to the app and edit it. All keys are optional.

| Key | Default | Meaning |
|---|---|---|
| `toggle_key` | `capslock` | Search mode on/off: `capslock`, `f1`–`f12`, `scrolllock`, `pause`, `insert`, `backquote` |
| `game_window_titles` | `["Forza Horizon 6"]` | Search mode only works while a window whose title contains one of these is focused (`[]` = any window). The FH6 title is a guess: check `quicksearch.log` if Caps Lock does nothing in game |
| `clear_after_seconds` | `4.0` | typed text clears after this idle time |
| `overlay_rows`, `overlay_results` | `6`, `30` | rows shown at once / results you can scroll through |
| `exit_search_after_pick` | `true` | Enter also leaves search mode |
| `jump_on_enter` | `true` | Enter finds the car in the game's list |
| `jump_click` | `true` | click the card (`false`: only hover it) |
| `save_debug_screens` | `false` | keep jump screenshots in `debug\` for troubleshooting |
| `auto_search_on_car_list` | `false` | see above |
| `screen_match_threshold` | `18.0` | auto mode sensitivity |
| `hotkey` | `ctrl+shift+space` | (`--window` mode) Modifiers `ctrl`, `alt`, `shift`, `win` plus a letter, digit, `F1`–`F24`, `space`, `insert`, `home`, `end`, `pageup`, `pagedown`, `pause`, `` ` `` |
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

Code layout: `jump.py` (find a car on screen and plan clicks), `ocr.py` (Windows OCR / tesseract), `search.py` (matching, ranking, nicknames; no UI), `data.py` (loading and validation), `keys.py` (which keys go to the search vs the game), `win32.py` (keyboard hook, click-through window, focused-window title), `screen.py` (car list detection), `ingame.py` (the overlay), `app.py` + `hotkey.py` (the `--window` mode), `config.py`.

## Not done yet / ideas

- Class badge colours are approximations.
- Jump to car: the Sort (X) and Jump (Backspace) menus are built from screenshots and a simulation; not yet tried live.
- Tray icon, start with Windows, multi-monitor placement.

## License

Source available, all rights reserved. You can read the code and build it for
personal use, but please don't re-upload it or share modified versions
without permission. See [LICENSE](LICENSE). Third-party components (Dear ImGui,
MinHook, nlohmann/json and others) keep their own licences, listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Unofficial fan mod, not affiliated with Microsoft or Playground Games.
