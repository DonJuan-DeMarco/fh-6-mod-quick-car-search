"""Runs the real OCR backend (Windows' built-in OCR on Windows, tesseract
elsewhere if installed) on an FH6 'My Cars' screenshot."""
import os
import shutil
import sys
import unittest
from pathlib import Path

from quicksearch.jump import card_matches, find_cards, find_tabs, tab_action
from quicksearch.search import Car, build_index

IMG = Path(__file__).with_name("fh6_mycars.jpg")


def have_backend():
    if sys.platform == "win32":
        try:
            import winrt.windows.media.ocr  # noqa: F401
            return True
        except ImportError:
            return False
    return shutil.which("tesseract") is not None


@unittest.skipUnless(have_backend() or os.environ.get("FH6QS_REQUIRE_OCR"), "no OCR backend installed")
class RealOcrTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        from PIL import Image

        from quicksearch.ocr import read_lines
        img = Image.open(IMG)
        cls.w, cls.h = img.size
        cls.lines = read_lines(img)
        cls.cards = find_cards(cls.lines, cls.w, cls.h)
        print("\nOCR cards:", [(c.title, c.year, c.brand) for c in cls.cards])
        print("OCR tabs:", [t.text for t in find_tabs(cls.lines, cls.w, cls.h)])
        print("OCR lines:", [(ln.text, ln.x, ln.y, ln.w, ln.h) for ln in cls.lines])

    def test_reads_cards(self):
        self.assertGreaterEqual(len(self.cards), 8)

    def test_finds_known_cars(self):
        for year, make, model in [(2001, "Acura", "Integra Type R"),
                                  (2017, "Alfa Romeo", "Giulia Quadrifoglio"),
                                  (2007, "Alfa Romeo", "8C Competizione")]:
            car = build_index(Car(id="x", make=make, model=model, year=year))
            self.assertTrue([c for c in self.cards if card_matches(c, car)], model)

    def test_cropped_tab_row(self):
        """What jump reads while moving through brands: only the tab row."""
        from PIL import Image

        from quicksearch.jump import tab_box
        from quicksearch.ocr import read_lines
        img = Image.open(IMG)
        box = tab_box(*img.size)
        lines = read_lines(img.crop(box))
        for ln in lines:
            ln.y += box[1]
        tabs = [t.text for t in find_tabs(lines, self.w, self.h)]
        print("cropped tab row:", tabs)
        self.assertIn("ALFA ROMEO", tabs)
        self.assertGreaterEqual(len(tabs), 3)

    def test_tabs(self):
        tabs = find_tabs(self.lines, self.w, self.h)
        self.assertEqual(tab_action(tabs, "Acura", self.w, self.h)[0], "click")
        self.assertEqual(tab_action(tabs, "BMW", self.w, self.h)[0], "page")


if __name__ == "__main__":
    unittest.main()
