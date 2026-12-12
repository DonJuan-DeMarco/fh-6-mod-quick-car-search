# FH6 Quick Search: in-game version (stage 1 prototype)

A `version.dll` that FH6 loads by itself and that draws the quick search inside the game's frame, so it feels in-game and works in exclusive fullscreen. It is a separate release line (`dll-v*` tags) next to the companion app, which stays as it is.

User instructions and the risk note: [INSTALL.txt](INSTALL.txt).

## How it works

| Part | File | What it does |
|---|---|---|
| Loading | `src/proxy.cpp`, `src/version.def` | Exports everything the real `version.dll` does and forwards each call to the one in System32. Only starts the search inside `forzahorizon6.exe`; also loads other mods' `*-version.dll` files (multiverse convention). |
| Start-up | `src/main.cpp` | `DllMain` only starts a thread. It reads `quicksearch/config.json` and `quicksearch/cars.json` next to the DLL and writes `quicksearch/quicksearch.log`. |
| Drawing | `src/overlay.cpp` | MinHook on DXGI `Present`/`Present1`/`ResizeBuffers(1)` (addresses found with a throwaway device and swap chain). Dear ImGui draws into the back buffer on the game's command queue, found by hooking swap chain creation (fallback: the first direct queue seen). When nothing is on screen it does no GPU work at all. |
| Keys | `src/input.cpp` | Low-level keyboard hook on its own thread, as in the companion app (`keys.py`): Caps Lock toggles search mode and the typed keys go to the search. |
| Hiding keys from DirectInput | `src/dinput.cpp` | FH6 has DirectInput 8 loaded and keys leaked past the keyboard hook. While searching, keyboard `GetDeviceState` reads searched keys as up and `GetDeviceData` drops their key-down events (key-ups always pass, so nothing sticks). The keyboard hook is also moved back to the front of the hook chain when search starts. |
| Other key paths (safety net) | `src/winkeys.cpp` | `GetAsyncKeyState`, `GetKeyState`, `GetKeyboardState`, Raw Input, and key messages in the game's queue (`GetMessage`/`PeekMessage`: searched keys become `WM_NULL`; logs showed key messages reaching the game on every other search although the keyboard hook blocked them). Also logs any other keyboard hook installed in the game. Each path logs the first time it hides a key. |
| Hiding keys from GameInput | `src/gameinput.cpp` | FH6 reads the keyboard through GameInput, which a keyboard hook can't block. While searching, GameInput keyboard readings report no keys; keys pressed during search stay hidden until released (so the Enter that picks a car doesn't open it). Done by hooking `IGameInputReading::GetKeyCount/GetKeyState` for interface versions v0 to v4 (slots and IIDs from the GameInput NuGet headers). |
| Search | `src/search.cpp` | Port of `quicksearch/search.py`. `tests/search_test.cpp` checks it against rankings from the Python app (`tests/make_expected.py` regenerates them). |
| UI | `src/app.cpp` | `"style": "cards"` (default): when the picked car's card is on screen, the game's grid is the UI (matches glow, the rest are ghosted, ENTER tag on the pick, typed text shrinks to the top); otherwise the game fades and blurs and a strip of game-style cards with pictures slides in. Both blend with short animations. `"style": "list"` keeps the companion overlay's rows. |
| Screen reading and pictures | `src/screen_view.cpp`, `src/view.cpp` | When search opens, one frame is copied and read with OCR on a worker thread: the cards on screen (boxes from `jump::find_cards`) and a small blurred copy for the background. Each identified card's picture is cut out at full size (328x178 at 1440p) and cached in `quicksearch\thumbs`; the jump adds pictures of the cards it passes. No pictures ship with the mod. `overlay.cpp` uploads them as textures (64-slot SRV heap, least recently used reuse). Windows OCR drops very short titles ("M3", "M5"), which lost those cards; `view::add_missing_titles` re-reads the title box enlarged ×3, else names the car when cars.json has only one of that make and year (used by the jump too). `tests/view_test.cpp` checks boxes, car names, the title repair and pixels on the My Cars fixture. |
| Jump to car | `src/jump.cpp`, `src/live_jump.cpp`, `src/ocr.cpp` | Enter finds the car in the game's list, like the companion app: `jump.cpp` is a port of `quicksearch/jump.py` (find cards and brand tabs in OCR text, plan the next click) and `tests/jump_test.cpp` checks it against the Python app on the same screenshots and simulated lists (`tests/make_jump_expected.py`). In the game, `overlay.cpp` copies the finished frame out of the back buffer in `Present` before the overlay draws, `ocr.cpp` reads it with Windows' built-in OCR (C++/WinRT, MSVC builds only), and `live_jump.cpp` clicks and presses arrow keys with `SendInput`, on a worker thread. |

It hooks only graphics and input API functions (DXGI, D3D12, DirectInput, GameInput), all outside the game's own code. It does not read or write game memory or patch game code.

## Build

Windows, Visual Studio 2022 and CMake 3.24+:

```
cmake -S dllmod -B dllmod/build -A x64
cmake --build dllmod/build --config Release
ctest --test-dir dllmod/build -C Release --output-on-failure
```

Dependencies (Dear ImGui 1.91.9, MinHook 1.3.4, nlohmann/json 3.11.3) are fetched by CMake at pinned versions. `dll-build.yml` does all this in GitHub Actions and, for a release tagged `dll-vX.Y.Z`, attaches `FH6QuickSearch-InGame-<tag>.zip`.

The search test also builds on Linux/macOS (`cmake -S dllmod -B build && cmake --build build && ctest --test-dir build`).

## Not done yet

- Jump to car is untested in the live game yet. Its layout numbers come from 2560x1440 "My Cars" screenshots; set `"save_debug_screens": true` to keep the frames it reads in `quicksearch\debug`.
- Stage 2 (selecting the car through the game itself) needs reverse engineering, see the plan doc.
- Controller input.
