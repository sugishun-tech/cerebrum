#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise both process lifetimes with a minimal scripted UCI opponent."""

from collections import Counter
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

import match


# Both sides see the same forced-mate opening. Only black needs to move.
OPENING = "f2f3 e7e5 g2g4"
CLIENT = """
import os
import sys
from pathlib import Path
log = Path(sys.argv[1]) / str(os.getpid())
def record(text):
    with log.open('a') as out:
        print(text, file=out)
ready = False
for line in sys.stdin:
    line = line.strip()
    if line == 'uci':
        record('start')
        print('id name Stub')
        print('option name Hash type spin default 16 min 1 max 64')
        print('option name Threads type spin default 1 min 1 max 8')
        print('uciok', flush=True)
    elif line == 'ucinewgame':
        record('reset')
        ready = False
    elif line == 'isready':
        record('ready')
        ready = True
        print('readyok', flush=True)
    elif line.startswith('go '):
        assert ready
        if sys.argv[2] == 'crash':
            record('crash')
            sys.exit(1)
        if sys.argv[2] == 'timeout':
            import time
            time.sleep(0.04)
            print('bestmove d8h4', flush=True)
        else:
            print('bestmove ' + sys.argv[2], flush=True)
    elif line == 'quit':
        record('quit')
        break
"""


class ProcessTests(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def run_match(self, reuse, jobs=1, move="d8h4", early_stop=False):
        folder = self.root / f"{reuse}-{jobs}-{move}"
        folder.mkdir()
        engine_args = ["-c", CLIENT, str(folder), move]
        args = SimpleNamespace(engine=sys.executable, baseline=sys.executable,
                               arg_a=engine_args, arg_b=engine_args, set_a=[], set_b=[],
                               threads=1, hash=16, nodes=32, tc=None, games=8,
                               max_plies=8, time_ratio=1., jobs=jobs, seed=18,
                               pairs_unique=False)
        if move == "timeout":
            args.nodes, args.tc = None, "0.005"
        if reuse:
            args.reuse_processes = True
        pending = match._pairs(args, [OPENING])
        try:
            games = next(pending) if early_stop else [game for pair in pending for game in pair]
        finally:
            pending.close()
        logs = [p.read_text().splitlines() for p in folder.iterdir()]
        for lines in logs:
            self.assertEqual(lines[:2], ["start", "ready"])
            self.assertIn(lines[-1], ("quit", "crash"))
            self.assertEqual(lines[2:-1], ["reset", "ready"] * lines.count("reset"))
        return games, logs

    def test_identical_games_and_resets(self):
        baseline, logs = self.run_match(False)
        self.assertEqual(len(logs), 16)
        self.assertTrue(all(r["termination"] == "checkmate" for r in baseline))
        for jobs in (1, 2):
            games, logs = self.run_match(True, jobs)
            self.assertEqual([g["pgn"] for g in games], [g["pgn"] for g in baseline])
            self.assertLessEqual(len(logs), 2 * jobs)
            self.assertEqual(sum(lines.count("reset") for lines in logs), 16)

    def test_discard_both_on_fault(self):
        for move, reason in [("0000", "illegal move"), ("crash", "engine failure"),
                             ("timeout", "time forfeit")]:
            games, logs = self.run_match(True, move=move)
            self.assertEqual(len(logs), 16)
            self.assertEqual(Counter(g["fault"] for g in games), {"A": 4, "B": 4})
            self.assertTrue(all(g["termination"] == reason for g in games))

    def test_cleanup_after_stop(self):
        for jobs in (1, 2):
            games, logs = self.run_match(True, jobs, early_stop=True)
            self.assertEqual(len(games), 2)
            self.assertTrue(all(lines[-1] == "quit" for lines in logs))

    def test_reject_limits(self):
        with self.assertRaises(ValueError):
            match.pair(None, None, {}, {}, OPENING, 1, 1, 16, nodes=0)


if __name__ == "__main__":
    unittest.main()
