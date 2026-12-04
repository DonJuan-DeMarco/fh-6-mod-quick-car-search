"""python -m quicksearch            in-game overlay (default)
python -m quicksearch --window   the v0.1 always-on-top search window
python -m quicksearch --demo     overlay driven by this window's keyboard, for trying without the game"""

import sys


def selftest(argv: list[str]) -> int:
    """Check the packaged app can load its data and OCR an image. Exit code 0 = ok."""
    from .data import load_cars
    cars, _ = load_cars()
    assert len(cars) > 100, "car list missing"
    if len(argv) > 1:
        from PIL import Image

        from .jump import find_cards
        from .ocr import read_lines
        img = Image.open(argv[1])
        cards = find_cards(read_lines(img), *img.size)
        assert len(cards) >= 5, f"only {len(cards)} cards read"
    return 0


def run(argv: list[str]) -> int:
    if argv and argv[0] == "--selftest":
        try:
            return selftest(argv)
        except Exception as e:  # report through the exit code and a file
            from .data import app_dir
            (app_dir() / "selftest-error.txt").write_text(repr(e))
            return 1
    if "--window" in argv:
        from .app import main
        return main()
    from .ingame import main
    return main(demo="--demo" in argv)


if __name__ == "__main__":
    raise SystemExit(run(sys.argv[1:]))
