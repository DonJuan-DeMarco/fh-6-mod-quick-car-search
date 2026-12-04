import json
import os
import unittest
from pathlib import Path

from quicksearch.data import DataError, load_cars, parse_car
from quicksearch.hotkey import HotkeyError, parse_hotkey
from quicksearch.search import normalize, search

ROOT = Path(__file__).resolve().parent.parent
SAMPLE = ROOT / "data" / "sample-cars.json"


def names(results, n=None):
    return [c.name for c in results[:n]]


class SearchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cars, _ = load_cars(SAMPLE)

    def test_empty_query_lists_everything_alphabetically(self):
        res = search(self.cars, "", limit=None)
        self.assertEqual(len(res), len(self.cars))
        self.assertEqual(res[0].make, "Bugatti")

    def test_prefix_ranks_first(self):
        self.assertEqual(names(search(self.cars, "sen"), 1), ["McLaren Senna"])

    def test_make_prefix(self):
        self.assertEqual(set(names(search(self.cars, "mcl"), 3)),
                         {"McLaren Senna", "McLaren P1", "McLaren F1"})

    def test_punctuation_is_ignored(self):
        for q in ("gtr", "gt-r", "GT R"):
            self.assertIn("Nissan GT-R", names(search(self.cars, q)), q)

    def test_alias(self):
        self.assertEqual(names(search(self.cars, "r34"), 1), ["Nissan Skyline GT-R V-Spec II"])
        self.assertEqual(names(search(self.cars, "ae86"), 1), ["Toyota Sprinter Trueno GT Apex"])

    def test_accents(self):
        self.assertIn("Lamborghini Huracán Performante", names(search(self.cars, "huracan")))

    def test_multiple_words_must_all_match(self):
        res = names(search(self.cars, "toyota supra"))
        self.assertEqual(set(res), {"Toyota Supra RZ", "Toyota GR Supra"})

    def test_initials(self):
        # "lfe" isn't a substring anywhere, but LaFerrari is a subsequence; initials
        # "fg" = Ford GT
        self.assertIn("Ford GT", names(search(self.cars, "fgt")))

    def test_typo_tolerant_subsequence(self):
        self.assertIn("Koenigsegg Jesko", names(search(self.cars, "kngsg")))

    def test_no_match(self):
        self.assertEqual(search(self.cars, "zzzz"), [])

    def test_class_filter(self):
        res = search(self.cars, "c:s2", limit=None)
        self.assertTrue(res)
        self.assertTrue(all(c.car_class == "S2" for c in res))

    def test_pi_and_year_filters(self):
        res = search(self.cars, "pi>=900 y<2015", limit=None)
        self.assertTrue(all(c.pi >= 900 and c.year < 2015 for c in res))
        self.assertIn("McLaren P1", names(res))

    def test_filter_plus_word(self):
        self.assertEqual(names(search(self.cars, "porsche c:b")), ["Porsche 911 Carrera RS"])

    def test_normalize(self):
        self.assertEqual(normalize("Mercedes-AMG  One!"), "mercedes amg one")


class DataTests(unittest.TestCase):
    def test_required_fields(self):
        with self.assertRaises(DataError):
            parse_car({"id": "x", "make": "A"})

    def test_bad_class(self):
        with self.assertRaises(DataError):
            parse_car({"id": "x", "make": "A", "model": "B", "class": "Z"})

    def test_extra_keys_kept(self):
        car = parse_car({"id": "x", "make": "A", "model": "B", "obtain": ["Autoshow"]})
        self.assertEqual(car.extra["obtain"], ["Autoshow"])
        self.assertIsNone(car.pi)

    def test_duplicate_ids(self, tmp=ROOT / "tests" / "_dup.json"):
        tmp.write_text(json.dumps({"cars": [{"id": "a", "make": "A", "model": "B"}] * 2}))
        try:
            with self.assertRaises(DataError):
                load_cars(tmp)
        finally:
            tmp.unlink()

    @unittest.skipUnless(os.environ.get("FH6QS_DATA"), "set FH6QS_DATA to test a real cars.json")
    def test_real_dataset_loads(self):
        cars, meta = load_cars(os.environ["FH6QS_DATA"])
        self.assertGreater(len(cars), 100)
        self.assertTrue(search(cars, "r34"))


class HotkeyTests(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(parse_hotkey("ctrl+shift+space"), (0x2 | 0x4, 0x20))
        self.assertEqual(parse_hotkey("alt+F2"), (0x1, 0x71))
        self.assertEqual(parse_hotkey("ctrl+k"), (0x2, ord("K")))

    def test_bad(self):
        with self.assertRaises(HotkeyError):
            parse_hotkey("hyper+space")


if __name__ == "__main__":
    unittest.main()
