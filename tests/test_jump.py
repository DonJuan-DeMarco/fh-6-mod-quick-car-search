import json
import unittest
from pathlib import Path

from quicksearch.jump import (card_matches, find_cards, find_panel, find_sort, find_tabs,
                              jump_to, tab_action)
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
        self.assertGreater(x, self.w * 0.75)       # right-most visible tab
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
    """A tiny FH6 car list. Brands wrap around; the selected brand's tab is
    shown second of 6; clicking a tab selects it; the grid shows 4 columns of
    3 cards starting at the selected brand, newest first (or by name); each
    arrow press scrolls one column, stopping at the end of the list."""
    W, H = 2560, 1440

    def __init__(self, owned, start=0, sort="year"):
        # Within a brand: newest first, or (like other sort orders) by name.
        within = (lambda c: -c.year) if sort == "year" else (lambda c: c.model)
        self.owned = sorted(owned, key=lambda c: (c.make.upper(), within(c)))
        self.brands = sorted({c.make.upper() for c in owned})
        self.sel = start
        self.col0 = None
        self.clicked = None
        self.keys = []
        self.tab_clicks = 0
        self.reads = []

    class Img:
        size = (2560, 1440)

    def grab(self):
        return self.Img()

    def visible_tabs(self):
        n = len(self.brands)
        return [self.brands[(self.sel - 1 + i) % n] for i in range(6)]

    def _cols(self):
        cols, col, last = [], [], None
        for c in self.owned:
            if (last and c.make != last) or len(col) == 3:
                cols.append(col)
                col = []
            col.append(c)
            last = c.make
        cols.append(col)
        return cols

    def read(self, img, box=None):
        self.reads.append("tabs" if box else "full")
        lines = [Line(b, 330 + i * 350, 225, 150, 25) for i, b in enumerate(self.visible_tabs())]
        cols = self._cols()
        if self.col0 is None:
            self.col0 = next(i for i, col in enumerate(cols) if col[0].make.upper() == self.brands[self.sel])
        for ci, colcars in enumerate(cols[self.col0:self.col0 + 4]):
            for ri, c in enumerate(colcars):
                x = 640 + ci * 450
                y = 300 + ri * 335
                lines.append(Line(c.model.upper(), x - 100, y, 200, 29))
                lines.append(Line(f"{c.year} {c.make.upper()}", x - 100, y + 35, 200, 24))
        if box:
            lines = [ln for ln in lines if box[1] <= ln.cy <= box[3]]
        return lines

    def click(self, x, y):
        if y < 260:
            self.tab_clicks += 1
            i = round((x - 405) / 350)
            self.sel = (self.sel - 1 + i) % len(self.brands)
            cols = self._cols()
            self.col0 = next(j for j, col in enumerate(cols) if col[0].make.upper() == self.brands[self.sel])
        else:
            self.clicked = (x, y)

    point = click

    def key(self, name, times=1):
        self.keys.append((name, times))
        last = max(0, len(self._cols()) - 4)
        self.col0 = min(last, max(0, self.col0 + (times if name == "right" else -times)))

    def wait(self, s):
        pass


class MenuGame:
    """FH6's car list with its own menus: the footer names the sort
    ("Jump to ..."), Backspace opens a 4-wide panel of groups (12 rows show;
    arrows move the highlight, the view follows it), X opens Sort Selection,
    clicking an entry picks it. Sorts: manufacturer, year (by decade, newest
    first), class (no grouping a card shows; here simply by model name)."""
    W, H = 2560, 1440
    LABELS = {"manufacturer": "Manufacturer", "year": "Year", "class": "Performance Class"}
    SORT_MENU = ["Manufacturer", "Performance Class", "Year", "Value", "Car Type", "Country", "Recently Added"]

    def __init__(self, owned, sort="manufacturer", col0=0):
        self.cars = list(owned)
        self.set_sort(sort)
        self.col0 = min(col0, max(0, len(self._cols()) - 4))
        self.panel = None        # None, "sort", or a group panel
        self.hl = 0              # highlighted entry in a group panel
        self.top = 0             # first visible row
        self.clicked = None
        self.keys = []
        self.reads = 0

    class Img:
        size = (2560, 1440)

    def set_sort(self, sort):
        self.sort = sort
        if sort == "manufacturer":
            self.owned = sorted(self.cars, key=lambda c: (c.make.upper(), -c.year))
            self.groups = sorted({c.make.upper() for c in self.cars})
        elif sort == "year":
            self.owned = sorted(self.cars, key=lambda c: -c.year)
            self.groups = sorted({f"{c.year // 10 * 10}S" for c in self.cars}, reverse=True)
        else:
            self.owned = sorted(self.cars, key=lambda c: c.model)
            self.groups = ["X CLASS", "R CLASS", "S2 CLASS", "S1 CLASS", "A CLASS"]

    def group_of(self, c):
        if self.sort == "manufacturer":
            return c.make.upper()
        if self.sort == "year":
            return f"{c.year // 10 * 10}S"
        return ""

    def _cols(self):
        cols, col, last = [], [], None
        for c in self.owned:
            g = self.group_of(c)
            if (col and g != last) or len(col) == 3:
                cols.append(col)
                col = []
            col.append(c)
            last = g
        cols.append(col)
        return cols

    def grab(self):
        return self.Img()

    @staticmethod
    def cell(text, cx, cy):
        return Line(text, cx - 100, cy - 15, 200, 30)

    def read(self, img, box=None):
        self.reads += 1
        if self.panel == "sort":
            return [self.cell("Sort Selection", 1280, 465)] + [
                self.cell(t, 1280, 555 + i * 72) for i, t in enumerate(self.SORT_MENU)]
        if self.panel:
            lines = [self.cell(self.LABELS[self.sort], 1280, 285)]
            for i, g in enumerate(self.groups):
                row = i // 4 - self.top
                if 0 <= row < 12:
                    lines.append(self.cell(g, 567 + (i % 4) * 469, 375 + row * 72))
            return lines
        lines = [Line(g, 330 + i * 350, 225, 150, 25) for i, g in enumerate(self.groups[:6])]
        for ci, colcars in enumerate(self._cols()[self.col0:self.col0 + 4]):
            for ri, c in enumerate(colcars):
                x, y = 640 + ci * 450, 300 + ri * 335
                lines.append(Line(c.model.upper(), x - 100, y, 200, 29))
                lines.append(Line(f"{c.year} {c.make.upper()}", x - 100, y + 35, 200, 24))
        lines.append(Line(f"Jump to {self.LABELS[self.sort]}", 1000, 1335, 400, 30))
        return lines

    def click(self, x, y):
        if self.panel == "sort":
            i = round((y - 555) / 72)
            self.set_sort({"Manufacturer": "manufacturer", "Year": "year"}.get(self.SORT_MENU[i], "class"))
            self.col0 = 0
            self.panel = None
        elif self.panel:
            i = (round((y - 375) / 72) + self.top) * 4 + round((x - 567) / 469)
            g = self.groups[i]
            self.col0 = next(j for j, col in enumerate(self._cols()) if self.group_of(col[0]) == g)
            self.panel = None
        else:
            self.clicked = (x, y)

    point = click

    def key(self, name, times=1):
        self.keys.append((name, times))
        if name == "x" and not self.panel:
            self.panel = "sort"
        elif name == "backspace" and not self.panel:
            self.panel = "groups"
            first = self._cols()[self.col0][0]
            self.hl = self.groups.index(self.group_of(first)) if self.sort != "class" else 0
            self.top = max(0, self.hl // 4 - 11)
        elif name == "esc":
            self.panel = None
        elif self.panel == "groups" and name in ("up", "down"):
            rows = (len(self.groups) + 3) // 4
            r = min(rows - 1, max(0, self.hl // 4 + (times if name == "down" else -times)))
            self.hl = r * 4 + self.hl % 4
            self.top = min(max(self.top, r - 11), r)
        elif not self.panel and name in ("left", "right"):
            last = max(0, len(self._cols()) - 4)
            self.col0 = min(last, max(0, self.col0 + (times if name == "right" else -times)))

    def wait(self, s):
        pass


BRANDS = ["AMG Transport Dynamics", "Abarth", "Acura", "Alfa Romeo", "Alumicraft", "Apollo", "Ariel",
          "Aston Martin", "Audi", "Austin-Healey", "Autozam", "BAC", "BMW", "Bentley", "Buick", "Cadillac",
          "Can-Am", "Casey Currie Motorsports", "Chevrolet", "Citroen", "Datsun", "De Tomaso", "DeBerti",
          "DeLorean", "Dodge", "Eunos", "Exomotive", "FIAT", "Ferrari", "Ford", "Formula Drift",
          "Funco Motorsports", "GMC", "GR", "Ginetta", "Gordon Murray Automotive", "HSV", "Hennessey", "Hillman",
          "Holden", "Honda", "Hyundai", "Jaguar", "Jeep", "Jimco", "KTM", "Koenigsegg", "Lamborghini", "Lancia",
          "Land Rover", "Lexus", "Lincoln", "Lotus", "Lucid", "MG", "MINI", "Maserati", "Mazda", "McLaren",
          "Mercedes-AMG"]


def many_brands():
    """60 real brand names (the panel needs scrolling), 1-4 cars each, years spread out."""
    cars = []
    for b, name in enumerate(BRANDS):
        for i in range(1 + b % 4):
            cars.append(car(1960 + (b * 7 + i * 13) % 64, name, f"Model {b}-{i}"))
    return cars


class MenuJumpTests(unittest.TestCase):
    def setUp(self):
        self.cars = many_brands()

    def pick(self, make, i=0):
        return [c for c in self.cars if c.make == make][i]

    def test_footer_and_panels_are_read(self):
        g = MenuGame(self.cars)
        self.assertEqual(find_sort(g.read(None), 2560, 1440), "manufacturer")
        g.key("backspace")
        key, cells = find_panel(g.read(None), 2560, 1440)
        self.assertEqual(key, "manufacturer")
        self.assertEqual(len(cells), 48)
        g.key("esc")
        g.key("x")
        key, cells = find_panel(g.read(None), 2560, 1440)
        self.assertEqual(key, "sort selection")
        self.assertEqual(len(cells), 7)

    def test_manufacturer_panel_far_down(self):
        g = MenuGame(self.cars)
        target = self.pick("Mercedes-AMG", 3)
        ok, msg = jump_to(target, g)
        self.assertTrue(ok, msg)
        self.assertIn(("backspace", 1), g.keys)
        self.assertIn(("down", 11), g.keys)       # scrolled the panel

    def test_manufacturer_panel_far_up(self):
        g = MenuGame(self.cars, col0=len(MenuGame(self.cars)._cols()) - 4)
        ok, msg = jump_to(self.pick("Abarth"), g)
        self.assertTrue(ok, msg)

    def test_year_sort_jumps_to_decade(self):
        g = MenuGame(self.cars, sort="year")
        target = min(self.cars, key=lambda c: c.year)
        ok, msg = jump_to(target, g)
        self.assertTrue(ok, msg)
        self.assertNotIn(("x", 1), g.keys)

    def test_class_sort_switches_to_manufacturer(self):
        g = MenuGame(self.cars, sort="class")
        ok, msg = jump_to(self.pick("Hennessey", 1), g)
        self.assertTrue(ok, msg)
        self.assertIn(("x", 1), g.keys)
        self.assertEqual(g.sort, "manufacturer")

    def test_not_owned_in_owned_brand(self):
        g = MenuGame(self.cars)
        ok, msg = jump_to(car(1999, "Lotus", "Nope"), g)
        self.assertFalse(ok)
        self.assertIn("isn't in this list", msg)

    def test_brand_not_owned_closes_panel(self):
        g = MenuGame(self.cars)
        ok, msg = jump_to(car(1999, "Zenvo", "TS1"), g)
        self.assertFalse(ok)
        self.assertIn("No Zenvo cars", msg)
        self.assertIsNone(g.panel)


class JumpSimulationTests(unittest.TestCase):
    def setUp(self):
        mk = [("Abarth", 3), ("Acura", 2), ("Alfa Romeo", 9), ("Audi", 2), ("BMW", 20),
              ("Cadillac", 2), ("Dodge", 3), ("Ferrari", 4), ("Ford", 4), ("Honda", 3),
              ("Jaguar", 2), ("Lexus", 2), ("Mazda", 3), ("Nissan", 5), ("Porsche", 4),
              ("Subaru", 2), ("Toyota", 4)]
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

    def order(self):
        return sorted({c.make.upper() for c in self.cars})

    def test_wraps_around_from_the_end(self):
        brands = self.order()
        self.game = FakeGame(self.cars, start=brands.index("TOYOTA"))
        ok, msg = jump_to(self.cars[0], self.game, order=brands)     # an Abarth
        self.assertTrue(ok, msg)
        self.assertLessEqual(self.game.tab_clicks, 2)

    def test_reads_only_tab_row_while_paging(self):
        brands = self.order()
        self.game = FakeGame(self.cars, start=brands.index("ALFA ROMEO"))
        target = next(c for c in self.cars if c.make == "Nissan")
        ok, msg = jump_to(target, self.game, order=brands)
        self.assertTrue(ok, msg)
        self.assertIn("tabs", self.game.reads)

    def test_empty_tab_row_read_falls_back_to_full_read(self):
        # v0.3.1 bug: the cropped tab-row read came back empty in the game.
        brands = self.order()
        self.game = FakeGame(self.cars, start=brands.index("ALFA ROMEO"))
        real_read = self.game.read
        self.game.read = lambda img, box=None: [] if box else real_read(img)
        target = next(c for c in self.cars if c.make == "Nissan")
        ok, msg = jump_to(target, self.game, order=brands)
        self.assertTrue(ok, msg)

    def test_short_way_left(self):
        brands = self.order()
        self.game = FakeGame(self.cars, start=brands.index("BMW"))
        target = next(c for c in self.cars if c.make == "Acura")
        ok, msg = jump_to(target, self.game, order=brands)
        self.assertTrue(ok, msg)
        self.assertLessEqual(self.game.tab_clicks, 3)     # two steps left, then the tab

    def test_list_not_sorted_by_year(self):
        # Sorted by name, the year doesn't say which way to scroll: the jump
        # goes to the end of the brand and back. (Vladyslav's BMW M3 miss.)
        self.game = FakeGame(self.cars, sort="name")
        target = next(c for c in self.cars if c.make == "BMW" and c.model == "Model 9")
        ok, msg = jump_to(target, self.game)
        self.assertTrue(ok, msg)

    def test_not_owned_unsorted_checks_whole_brand(self):
        self.game = FakeGame(self.cars, sort="name")
        ok, msg = jump_to(car(2010, "BMW", "Z9"), self.game)
        self.assertFalse(ok)
        self.assertIn("isn't in this list", msg)

    def test_started_mid_brand_wrong_guess_turns_back(self):
        brands = self.order()
        self.game = FakeGame(self.cars, start=brands.index("BMW"), sort="name")
        self.game.read(None)          # place the view, then move into the middle of BMW
        self.game.key("right", 3)
        target = next(c for c in self.cars if c.make == "BMW" and c.model == "Model 0")
        ok, msg = jump_to(target, self.game)
        self.assertTrue(ok, msg)

    def test_blank_read_is_retried(self):
        real_read = self.game.read
        calls = []

        def read(img, box=None):
            calls.append(1)
            return [] if len(calls) == 1 else real_read(img, box)
        self.game.read = read
        ok, msg = jump_to(self.cars[0], self.game)
        self.assertTrue(ok, msg)

    def test_short_titles_with_ocr_confusions(self):
        from quicksearch.jump import Card
        self.assertTrue(card_matches(Card("18", 2015, "BMW", 0, 0), car(2015, "BMW", "i8")))
        self.assertTrue(card_matches(Card("IX XDRlVE50", 2022, "BMW", 0, 0), car(2022, "BMW", "iX xDrive50")))
        self.assertFalse(card_matches(Card("M3", 2005, "BMW", 0, 0), car(2005, "BMW", "M5")))

    def test_brand_missing(self):
        ok, msg = jump_to(car(2000, "Ferrari", "F50"), self.game)
        self.assertFalse(ok)


if __name__ == "__main__":
    unittest.main()
