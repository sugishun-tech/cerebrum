"""Run with python3 tests/test_tune.py. No engine binary is required."""
import contextlib
from io import StringIO
import json
from pathlib import Path
import sys
import tempfile
import tomllib
import unittest
from unittest.mock import patch
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

import tune


def outcome(eng1, eng2, options_a, options_b, *args, **kwargs):
    """Test objective with one optimum, used only in these unit tests."""
    a = options_a["Cerebrum.X"]
    b = options_b["Cerebrum.X"]
    score = .5 + .5 * ((a > b) - (a < b))
    return [{"score": score, "fault": "", "a_white": white, "pgn": ""} for white in (True, False)]


class TuningTests(unittest.TestCase):
    def test_integer_projection(self):
        for lo, x, hi in [(0, 0, 1), (0, 1, 1), (-1024, 5, 1024), (-50, 0, 24)]:
            params = [tune.Param("X", lo, x, hi, "testing")]
            center = {"X": x}
            for k in range(300):
                a, b = tune.perturb(params, center, k, 42, .10)
                self.assertNotEqual(a, b)
                self.assertTrue(all(lo <= p["X"] <= hi for p in [a, b]))
                score = float(a["X"] > b["X"])
                new = tune.update(params, center, k, a, b, score, .05, .10)
                self.assertTrue(center["X"] <= new["X"] <= hi)
                center = new
            self.assertEqual(round(center["X"]), hi)

    def test_bounds(self):
        params = [tune.Param("X", 1, 3, 6, "one"), tune.Param("Y", 0, 0, 2, "two")]
        self.assertEqual(tune.choose_params(params, ["two"], []), params[1:])
        self.assertEqual(tune.choose_params(params, [], ["X:2:5"])[0].span, 3)
        for spec in ["X:0:5", "X:4:6", "X:3:3", "Z"]:
            with self.assertRaises(ValueError):
                tune.choose_params(params, [], [spec])

    def test_resume(self):
        # Compare an interrupted trajectory with a fresh, uninterrupted run.
        with tempfile.TemporaryDirectory() as tmp, patch.object(
                tune, "catalog", return_value=[tune.Param("X", 1, 51, 101, "one")]), \
                patch.object(tune.match, "pair", side_effect=outcome) as paired, \
                contextlib.redirect_stdout(StringIO()):
            def execute(name, *extra):
                argv = ["tune.py", "--engine", sys.executable, "--games", "8", "--batch", "2",
                        "--select-every", "2", "--select-games", "2", "--holdout-games", "2",
                        "--output", str(Path(tmp) / name), *extra]
                with patch.object(sys, "argv", argv):
                    tune.main()
            execute("normal")
            self.assertEqual(paired.call_count, 7)
            paired.reset_mock()
            original = tune.update
            with patch.object(tune, "update", side_effect=[original([tune.Param("X", 1, 51, 101, "one")],
                    {"X": 51}, 0, {"X": 61}, {"X": 41}, 1, .05, .10), KeyboardInterrupt]):
                with self.assertRaises(KeyboardInterrupt):
                    execute("test")
            run = Path(tmp) / "test.run"
            with (run / "history.jsonl").open("ab") as f:
                f.write(b"partial row")
            execute("test", "--resume")
            self.assertEqual((run / "history.jsonl").read_bytes(),
                             (Path(tmp) / "normal.run" / "history.jsonl").read_bytes())
            self.assertGreater(tomllib.loads((Path(tmp) / "test").read_text())["X"], 51)
            self.assertEqual(json.loads((run / "state.json").read_bytes())["stage"], "done")
            self.assertEqual(paired.call_count, 8)
            execute("test", "--resume")
            self.assertEqual(paired.call_count, 8)
            with self.assertRaises(ValueError):
                execute("test", "--resume", "--seed", "7")


if __name__ == "__main__":
    unittest.main()
