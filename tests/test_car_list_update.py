"""Tests for the car list update scripts (scripts/fetch_official.py, scripts/car_changes.py)."""
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import car_changes  # noqa: E402
import fetch_official  # noqa: E402

PAGE = """<html><body>
<h1>Forza Horizon 6 Car List</h1>
<p>Updated <b>December 2026</b></p>
<table><tr><td>Unrelated layout table</td></tr></table>
<table>
 <thead><tr><th>Make</th><th>Car Name</th><th>Car Type</th><th>Car Class</th>
  <th>Country</th><th>Collection</th><th>Add-Ons</th></tr></thead>
 <tbody>
  <tr><td>Abarth</td><td> 1968 Abarth 595 esseesse </td><td>Cult Cars</td><td>100 D</td>
   <td>Italy</td><td>Autoshow, Wheelspin</td><td></td></tr>
  <tr><td>Nissan</td><td>1996 Nissan NISMO 400R</td><td>Retro Sports Cars</td><td>643&nbsp;A</td>
   <td>Japan</td><td>Autoshow DLC</td><td>Car Pass</td></tr>
  <tr><td colspan="7">Series 9 cars below</td></tr>
  <tr><td>Citro&euml;n</td><td>1955 Citro&euml;n 2CV</td><td>Cult Cars</td><td>100 D</td>
   <td>France</td><td>Seasonal</td><td></td></tr>
 </tbody>
</table></body></html>"""


class FetchOfficialTest(unittest.TestCase):
    def test_extracts_car_rows_in_tsv_order(self):
        rows, note = fetch_official.extract(PAGE)
        self.assertEqual(rows, [
            ["Abarth", "1968 Abarth 595 esseesse", "Cult Cars", "100 D", "Italy", "Autoshow, Wheelspin", ""],
            ["Nissan", "1996 Nissan NISMO 400R", "Retro Sports Cars", "643 A", "Japan", "Autoshow DLC", "Car Pass"],
            ["Citroën", "1955 Citroën 2CV", "Cult Cars", "100 D", "France", "Seasonal", ""],
        ])
        self.assertEqual(note, "Updated December 2026")

    def test_columns_found_by_header_not_position(self):
        page = PAGE.replace("<th>Make</th><th>Car Name</th>", "<th>Car Name</th><th>Make</th>")
        page = page.replace("<td>Nissan</td><td>1996 Nissan NISMO 400R</td>",
                            "<td>1996 Nissan NISMO 400R</td><td>Nissan</td>")
        rows, _ = fetch_official.extract(page)
        self.assertIn(["Nissan", "1996 Nissan NISMO 400R", "Retro Sports Cars", "643 A", "Japan",
                       "Autoshow DLC", "Car Pass"], rows)

    def test_refuses_to_write_a_short_list(self):
        with tempfile.TemporaryDirectory() as d:
            page, out = Path(d) / "page.html", Path(d) / "out.tsv"
            page.write_text(PAGE, encoding="utf-8")
            self.assertEqual(fetch_official.main(["--html", str(page), "--out", str(out)]), 3)
            self.assertFalse(out.exists())
            self.assertEqual(fetch_official.main(["--html", str(page), "--out", str(out), "--min-rows", "3"]), 0)
            lines = out.read_text(encoding="utf-8").splitlines()
            self.assertTrue(lines[0].startswith("# source: https://forza.net/fh6cars | read: "))
            self.assertTrue(lines[0].endswith("| page: Updated December 2026"))
            self.assertEqual(len(lines), 4)


def car(cid, **kw):
    base = {"id": cid, "display_name": cid, "class": "A", "pi": 650, "type": "T", "country": "Japan",
            "obtain": ["Seasonal"], "addon": None, "aliases": []}
    base.update(kw)
    return base


class CarChangesTest(unittest.TestCase):
    def test_same_list_has_no_changes(self):
        cars = {"a": car("a")}
        self.assertEqual(car_changes.describe(cars, dict(cars)), "")

    def test_lists_added_removed_and_changed(self):
        old = {"a": car("a"), "b": car("b")}
        new = {"a": car("a", pi=660), "c": car("c", aliases=["r33"], addon="Car Pass")}
        text = car_changes.describe(old, new)
        self.assertIn("### New cars (1)", text)
        self.assertIn("| c | A 650 | T | Seasonal (Car Pass) | r33 |", text)
        self.assertIn("### Removed from the official list (1)", text)
        self.assertIn("- b", text)
        self.assertIn("- a: pi 650 → 660", text)

    def test_new_car_without_nicknames_is_flagged(self):
        text = car_changes.describe({}, {"x": car("x")})
        self.assertIn("**none yet**", text)
        self.assertIn("`x`", text)

    def test_real_dataset_loads(self):
        cars = car_changes.load(ROOT / "data" / "cars.json")
        self.assertGreater(len(cars), 600)
        self.assertEqual(json.loads((ROOT / "data" / "cars.json").read_text(encoding="utf-8"))["schema_version"], 1)


if __name__ == "__main__":
    unittest.main()
