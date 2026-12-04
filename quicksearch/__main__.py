"""python -m quicksearch            in-game overlay (default)
python -m quicksearch --window   the v0.1 always-on-top search window
python -m quicksearch --demo     overlay driven by this window's keyboard, for trying without the game"""

import sys


def run(argv: list[str]) -> int:
    if "--window" in argv:
        from .app import main
        return main()
    from .ingame import main
    return main(demo="--demo" in argv)


if __name__ == "__main__":
    raise SystemExit(run(sys.argv[1:]))
