# SPDX-License-Identifier: MIT
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import flat_field


def grid():
    return {
        "width": 3992,
        "height": 3000,
        "tiles": [
            {
                "row": row,
                "col": col,
                "count": 7802 if col % 3 == 0 else 7896,
                "rgb": [100, 150, 200],
                "unclipped_rgb": [100, 150, 200],
                "clipped_fraction": 0,
            }
            for row in range(8)
            for col in range(12)
        ],
    }


class FlatFieldTest(unittest.TestCase):
    def setUp(self):
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.a = Path(root.name) / "before.json"
        self.b = Path(root.name) / "after.json"
        self.a.write_text(json.dumps(grid()))

    def invoke(self, *args):
        return subprocess.run(
            [sys.executable, "-B", flat_field.__file__, *args],
            check=False,
            text=True,
            capture_output=True,
        )

    def test_processed_change_and_orientation(self):
        scene = grid()
        for t in scene["tiles"]:
            # Slight global gain change, with red falloff at the upper left.
            red = 84 if t["row"] < 2 and t["col"] < 2 else 105
            t["rgb"] = t["unclipped_rgb"] = [red, 150, 200]
        scene["tiles"].reverse()
        self.b.write_text(json.dumps(scene))
        result = self.invoke("--matched-setup", self.a, self.b)
        self.assertEqual(result.returncode, 0, result.stderr)
        report = json.loads(result.stdout)
        self.assertEqual(report["R"]["candidate_pct"]["top_left"], 80)
        self.assertEqual(
            report["R"]["delta_pp"],
            {
                "top_left": -20,
                "top_right": 0,
                "bottom_left": 0,
                "bottom_right": 0,
                "left_minus_right": -5,
                "top_minus_bottom": -3.333,
            },
        )
        self.assertEqual(report["B"]["reference_pct"]["top_left"], 100)
        self.assertFalse(any(report["G"]["delta_pp"].values()))

    def test_requires_matched_distinct_files(self):
        self.b.write_text(self.a.read_text())
        for args in [(self.a, self.b), ("--matched-setup", self.a, self.a)]:
            result = self.invoke(*args)
            self.assertFalse(result.stdout)
            self.assertNotEqual(result.returncode, 0)

    def test_mismatched_center_in_one_channel(self):
        scene = grid()
        for t in scene["tiles"]:
            t["rgb"][1] = t["unclipped_rgb"][1] = 166
        self.b.write_text(json.dumps(scene))
        result = self.invoke("--matched-setup", self.a, self.b)
        self.assertEqual(result.returncode, 1)
        self.assertFalse(result.stdout)
        self.assertIn("center", result.stderr)

    def test_invalid_tiles(self):
        for change in [
            {"row": False},
            {"row": -1},
            {"col": 12},
            {"row": 1},
            {"count": 7896},
            {"clipped_fraction": 0.00013},
            {"clipped_fraction": 1, "unclipped_rgb": None},
            {"clipped_fraction": False},
            {"rgb": [100, 150]},
            {"unclipped_rgb": [True, 150, 200]},
            {"rgb": [101, 150, 200]},
        ]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                scene = grid()
                scene["tiles"][0].update(change)
                self.b.write_text(json.dumps(scene))
                flat_field.read_grid(self.b)

    def test_dark_clipped_or_nonfinite_means(self):
        for v in [31, 250, float("nan"), float("inf")]:
            with self.subTest(v=v), self.assertRaises(ValueError):
                scene = grid()
                t = scene["tiles"][0]
                t["rgb"] = t["unclipped_rgb"] = [v, 150, 200]
                self.b.write_text(json.dumps(scene))
                flat_field.read_grid(self.b)

    def test_invalid_file_or_layout(self):
        for data in [
            '{"height": 3000,' + self.a.read_text()[1:],
            json.dumps(dict(grid(), width=4000)),
            json.dumps(dict(grid(), tiles=grid()["tiles"][:-1])),
            self.a.read_text() + " " * 65536,
        ]:
            with self.assertRaises(ValueError):
                self.b.write_text(data)
                flat_field.read_grid(self.b)


if __name__ == "__main__":
    unittest.main()
