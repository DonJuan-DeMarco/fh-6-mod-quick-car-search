import json
import unittest
from pathlib import Path

from quicksearch.jump import (card_matches, find_cards, find_tabs, jump_to,
                              tab_action)
from quicksearch.ocr import Line, Word, group_lines
from quicksearch.search import Car, build_index

FIX = Path(__file__).with_name("fixtures_mycars_words.json")


def car(year, make, model):
    return build_index(Car(id=f"{year}-{make}-{model}", make=make, model=model, year=year))


class ScreenshotTests(unittest.TestCase):
    """OCR words captured (tesseract) from a real FH6 'My Cars' screenshot, 2560x1440."""

    @classmethod
    def setUpClass(cls):
        d = json.loads(FIX.read_text())
        cls.w, cls.h = d["size"]
        cls.lines = group_lines([Word(*x) for x in d["words"]])
        cls.cards = find_cards(cls.lines, cls.w, cls.h)
        cls.tabs = find_tabs(cls.lines, cls.w, cls.h)

    def hit(self, c):
        return [k for k in self.cards if card_matches(k, c)]

    def test_cards_found(self):
        titles = {k.title for k in self.cards}
        self.assertIn("INTEGRA TYPE R", titles)
        self.assertIn("GIULIA QUADRIFOGLIO", titles)
        self.assertGreaterEqual(len(self.cards), 8)

    def test_exact_and_truncated_titles(self):
        self.assertTrue(self.hit(car(2017, "Alfa Romeo", "Giulia Quadrifoglio")))
        self.assertTrue(self.hit(car(1965, "Alfa Romeo", "Giulia Sprint GTA Stradale")))
        self.assertTrue(self.hit(car(1968, "Alfa Romeo", "Autodelta Tipo 33/2 Daytona")))
        self.assertTrue(self.hit(car(2001, "Acura", "Integra Type R")))

    def test_wrong_year_or_model_not_matched(self):
        self.assertFalse(self.hit(car(2021, "Alfa Romeo", "Giulia Quadrifoglio")))
        self.assertFalse(self.hit(car(2014, "Alfa Romeo", "4C")))

    def test_click_point_is_on_card_below_text(self):
        k = self.hit(car(2017, "Alfa Romeo", "Giulia Quadrifoglio"))[0]
        self.assertTrue(1050 < k.x < 1400 and 700 < k.y < 940, k)

    def test_tabs(self):
        names = [t.text for t in self.tabs]
        self.assertIn("ACURA", names)
        self.assertIn("ALFA ROMEO", names)
        self.assertEqual(tab_action(self.tabs, "Acura", self.w, self.h)[0], "click")
        kind, x, _ = tab_action(self.tabs, "BMW", self.w, self.h)
        self.assertEqual(kind, "page")
        self.assertGreater(x, self.w * 0.9)        # right arrow
        self.assertEqual(tab_action(self.tabs, "Abarth", self.w, self.h)[0], "click")


class WindowsOcrFixtureTests(unittest.TestCase):
    """Lines Windows' OCR returned for the same screenshot. It dropped the
    '<year> <BRAND>' line on the whole top row of cards."""

    @classmethod
    def setUpClass(cls):
        d = json.loads(FIX.with_name("fixtures_mycars_winocr_lines.json").read_text())
        cls.w, cls.h = d["size"]
        cls.lines = [Line(*x) for x in d["lines"]]
        cls.cards = find_cards(cls.lines, cls.w, cls.h)

    def hit(self, c):
        return [k for k in self.cards if card_matches(k, c)]

    def test_top_row_found_without_subtitle(self):
        for year, model in [(2021, "Giulia GTAm"), (1992, "155 Q4")]:
            k = self.hit(car(year, "Alfa Romeo", model))
            self.assertTrue(k, model)
            self.assertLess(k[0].y, 600)     # top row
        self.assertTrue(self.hit(car(1965, "Alfa Romeo", "Giulia Sprint GTA Stradale")))

    def test_junk_not_cards(self):
        titles = {k.title for k in self.cards}
        for junk in ("RARE", "EPIC", "m 700", "NEW", "LEGENDARY", "COMMON"):
            self.assertNotIn(junk, titles)

    def test_tabs_and_cut_off_card(self):
        tabs = [t.text for t in find_tabs(self.lines, self.w, self.h)]
        self.assertIn("AMG TRANSPORT...", tabs)
        self.assertNotIn("M12S WAF", {k.title for k in self.cards})   # half-visible card

    def test_year_mismatch_still_rejected(self):
        self.assertFalse(self.hit(car(2017, "Alfa Romeo", "8C Competizione")))


class FakeGame:
    """A tiny car list: brands in tabs (4 visible), cards 3 per column, 4 columns visible."""
    W, H = 2560, 1440

    def __init__(self, owned):
        self.owned = sorted(owned, key=lambda c: (c.make.upper(), -c.year))
        self.brands = sorted({c.make.upper() for c in owned})
        self.tab0 = 0
        self.col0 = 0
        self.clicked = None
        self.keys = []

    class Img:
        size = (2560, 1440)

    def grab(self):
        return self.Img()

    def read(self, img):
        lines = []
        for i, b in enumerate(self.brands[self.tab0:self.tab0 + 4]):
            lines.append(Line(b, 400 + i * 450, 225, 150, 25))
        # column-major layout, brands start on a new column
        cols, col, row, last = [], [], 0, None
        for c in self.owned:
            if (last and c.make != last) or len(col) == 3:
                cols.append(col)
                col = []
            col.append(c)
            last = c.make
        cols.append(col)
        for ci, colcars in enumerate(cols[self.col0:self.col0 + 4]):
            for ri, c in enumerate(colcars):
                x = 640 + ci * 450
                y = 300 + ri * 335
                lines.append(Line(c.model.upper(), x - 100, y, 200, 29))
                lines.append(Line(f"{c.year} {c.make.upper()}", x - 100, y + 35, 200, 24))
        self._cols = cols
        return lines

    def click(self, x, y):
        if y < 260:
            if x < 300:
                self.tab0 = max(0, self.tab0 - 1)
            elif x > 2300:
                self.tab0 = min(len(self.brands) - 1, self.tab0 + 1)
            else:
                b = self.brands[self.tab0 + round((x - 475) / 450)]
                self.col0 = next(i for i, col in enumerate(self._cols) if col[0].make.upper() == b)
        else:
            self.clicked = (x, y)

    point = click

    def key(self, name, times=1):
        self.keys.append((name, times))
        self.col0 = max(0, self.col0 + (times if name == "right" else -times))

    def wait(self, s):
        pass


class JumpSimulationTests(unittest.TestCase):
    def setUp(self):
        mk = [("Abarth", 3), ("Acura", 2), ("Alfa Romeo", 9), ("Audi", 2), ("BMW", 20),
              ("Ford", 4), ("Nissan", 5), ("Toyota", 4)]
        self.cars = [car(2020 - i, m, f"Model {i}") for m, n in mk for i in range(n)]
        self.game = FakeGame(self.cars)

    def test_visible_car_is_clicked(self):
        ok, _ = jump_to(self.cars[0], self.game)
        self.assertTrue(ok)
        self.assertIsNotNone(self.game.clicked)

    def test_far_brand_via_tab_paging_and_scrolling(self):
        target = next(c for c in self.cars if c.make == "BMW" and c.model == "Model 19")
        ok, msg = jump_to(target, self.game)
        self.assertTrue(ok, msg)
        self.assertTrue(self.game.keys)          # had to scroll inside BMW

    def test_last_brand(self):
        target = next(c for c in self.cars if c.make == "Toyota" and c.model == "Model 3")
        ok, msg = jump_to(target, self.game)
        self.assertTrue(ok, msg)

    def test_not_owned(self):
        ok, msg = jump_to(car(1999, "BMW", "Z9"), self.game)
        self.assertFalse(ok)
        self.assertIn("isn't in this list", msg)

    def test_brand_missing(self):
        ok, msg = jump_to(car(2000, "Ferrari", "F50"), self.game)
        self.assertFalse(ok)


if __name__ == "__main__":
    unittest.main()
