# SPDX-License-Identifier: GPL-3.0-or-later
"""Run headlessly: python3 test_engine.py [path/to/stockfish [path/to/cerebrum]]"""

from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import textwrap
import unittest

import chess
from PyQt5.QtCore import QCoreApplication, QEventLoop, QTimer
from engine import Engine, _position, _summary

app = QCoreApplication.instance() or QCoreApplication([])
binaries = []


def wait_until(predicate, ms=4000):
    """Pump Qt without a display and ensure a hung child can't hang tests."""
    if predicate():
        return True
    loop = QEventLoop()
    tick = QTimer()
    tick.timeout.connect(lambda: loop.quit() if predicate() else None)
    deadline = QTimer()
    deadline.setSingleShot(True)
    deadline.timeout.connect(loop.quit)
    tick.start(5)
    deadline.start(ms)
    loop.exec()
    tick.stop()
    deadline.stop()
    return predicate()


class Tests(unittest.TestCase):
    def setUp(self):
        self.temp = TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.engine = Engine()
        self.addCleanup(self.engine.wait_for_exit)
        self.events = []
        self.errors = []
        for name in ["ready", "move", "info"]:
            getattr(self.engine, name).connect(lambda s, key=name: self.events.append((key, s)))
        self.engine.failed.connect(self.errors.append)

    @property
    def moves(self):
        return [s for key, s in self.events if key == "move"]

    def fake(self, on_search, *, handshake=True, stop_response=False):
        script = Path(self.temp.name) / "demo UCI"
        script.write_text(
            f"""#!{sys.executable}
import sys
def reply(s):
    print(s, flush=True)
n = 0
position = None
for line in sys.stdin:
    cmd = line.strip()
    if cmd == 'uci' and {handshake}:
        reply('id name テスト')
        reply('option name Threads type spin default 1 min 1 max 2')
        reply('option name Hash type spin default 16 min 1 max 64')
        reply('uciok')
    if cmd == 'isready':
        reply('readyok')
    if cmd.startswith('position '):
        position = cmd
    if cmd == 'stop' and {stop_response}:
        reply('bestmove e2e4')
    if cmd == 'quit':
        break
    if cmd.startswith('go '):
        n += 1
""" + textwrap.indent(textwrap.dedent(on_search).strip(), "        ") + "\n",
            encoding="utf-8",
        )
        script.chmod(0o700)
        self.engine.start(str(script), 1, 16)

    def test_options_queued_play_and_reuse(self):
        self.fake("""
            reply('info depth 6 multipv 1 score cp 42 nodes 200')
            reply('bestmove e2e4 ponder c7c5' if n == 1 else 'bestmove c7c5')
            reply('bestmove a2a3')
        """)
        b = chess.Board()
        self.engine.play(b, 100)
        b.push_uci("e2e4")
        self.assertTrue(wait_until(lambda: self.moves))
        self.engine.play(b, 100)
        self.assertTrue(wait_until(lambda: len(self.moves) == 2))
        self.assertEqual(
            self.events,
            [
                ("ready", "テスト"),
                ("info", "深さ 6  ·  +0.42"),
                ("move", "e2e4"),
                ("info", "深さ 6  ·  -0.42"),
                ("move", "c7c5"),
            ],
        )
        self.assertEqual(self.errors, [])

    def test_supersede_running(self):
        self.fake(
            """
            if n == 1:
                reply('info depth 1 score cp 200')
            else:
                reply('bestmove c7c5')
        """,
            stop_response=True,
        )
        self.engine.play(chess.Board(), 5000)
        self.assertTrue(wait_until(lambda: len(self.events) == 2))
        board = chess.Board()
        board.push_uci("e2e4")
        self.engine.play(board, 25)
        self.assertTrue(wait_until(lambda: self.moves))
        self.assertEqual(self.moves, ["c7c5"])
        self.assertFalse(self.errors)

    def test_shutdown_during_search(self):
        self.fake("reply('info depth 7 score mate -2')", stop_response=True)
        self.engine.play(chess.Board(), 2000)
        self.assertTrue(wait_until(lambda: len(self.events) == 2))
        self.engine.shutdown()
        self.engine.shutdown()
        self.engine.wait_for_exit()
        self.assertFalse(self.moves or self.errors)

    def test_shutdown_during_startup(self):
        self.fake("reply('bestmove e2e4')")
        self.engine.play(chess.Board(), 50)
        self.engine.wait_for_exit()
        self.assertFalse(self.events or self.errors)

    def test_rejected_position_discards_even_a_legal_reply(self):
        self.fake("""
            reply('info string Invalid position')
            reply('bestmove e2e4')
        """)
        self.engine.play(chess.Board(), 100)
        self.assertTrue(wait_until(lambda: self.errors))
        self.assertIn("局面", self.errors[0])
        self.assertFalse(self.moves)

    def test_tabs_in_rejection_still_discard_reply(self):
        self.fake("""
            reply('info\\tstring   Invalid  position')
            reply('bestmove e2e4')
        """)
        self.engine.play(chess.Board(), 50)
        self.assertTrue(wait_until(lambda: self.errors or self.moves))
        self.assertFalse(self.moves)
        self.assertIn("局面", self.errors[0])

    def test_queued_position_snapshot_includes_original_history(self):
        board = chess.Board("r3k2r/8/8/8/8/8/8/R3K2R b KQkq - 0 71")
        board.push_uci("e8g8")
        self.fake("""
            assert position == 'position fen r3k2r/8/8/8/8/8/8/R3K2R b KQkq - 0 71 moves e8g8'
            reply('info\\tdepth  4 score cp 25')
            reply('bestmove\\te1c1')
        """)
        self.engine.play(board, 50)
        board.clear()
        self.assertTrue(wait_until(lambda: self.errors or self.moves))
        self.assertFalse(self.errors)
        self.assertIn(("info", "深さ 4  ·  +0.25"), self.events)
        self.assertEqual(self.moves, ["e1c1"])

    def test_broken_engine(self):
        self.fake("reply('bestmove e2e5')")
        self.engine.play(chess.Board(), 100)
        self.assertTrue(wait_until(lambda: self.errors))
        self.assertIn("非合法手", self.errors[0])
        self.assertFalse(self.moves)

    def test_failed_start(self):
        self.engine.start(str(Path(self.temp.name) / "missing"), 1, 16)
        self.assertTrue(wait_until(lambda: self.errors))
        self.assertEqual(len(self.errors), 1)

    def test_connect_timeout(self):
        self.engine.CONNECT_MS = 250
        self.fake("pass", handshake=False)
        self.assertTrue(wait_until(lambda: self.errors))
        self.assertIn("UCI", self.errors[0])

    def test_search_timeout(self):
        self.engine.GRACE_MS = self.engine.STOP_MS = 50
        self.fake("pass")
        self.engine.play(chess.Board(), 50)
        self.assertTrue(wait_until(lambda: self.errors))
        self.assertIn("探索停止", self.errors[0])

    def test_crash(self):
        self.fake("sys.exit(4)")
        self.engine.play(chess.Board(), 100)
        self.assertTrue(wait_until(lambda: self.errors))
        self.assertFalse(self.moves)

    def test_positions_and_scores(self):
        b = chess.Board()
        for _ in range(2):
            for m in ["g1f3", "g8f6", "f3g1", "f6g8"]:
                b.push_uci(m)
        self.assertEqual(_position(b), "position startpos moves" + 2 * " g1f3 g8f6 f3g1 f6g8")
        self.assertEqual(_summary("info depth 20 score mate 2", chess.BLACK), "深さ 20  ·  #-2")
        self.assertFalse(_summary("info depth 4 score cp 20 lowerbound", chess.BLACK))
        self.assertFalse(_summary("info depth 4 multipv 2 score cp 20", chess.WHITE))
        self.assertFalse(_summary("info depth 4 string old score cp 999", chess.WHITE))
        self.assertEqual(_summary("info depth 4 score cp 15 string lowerbound multipv 2",
                                  chess.BLACK), "深さ 4  ·  -0.15")

    def test_real(self):
        if not binaries:
            self.skipTest("pass executable paths for end-to-end checks")
        for path in binaries:
            with self.subTest(path=path):
                proc = Engine()
                moves, errors, names, info = [], [], [], []
                proc.ready.connect(names.append)
                proc.move.connect(moves.append)
                proc.failed.connect(errors.append)
                proc.info.connect(info.append)
                try:
                    proc.start(path, 1, 16)
                    b = chess.Board()
                    for i in range(4):
                        proc.play(b, 100)
                        self.assertTrue(wait_until(lambda: len(moves) > i or errors, 25000))
                        self.assertFalse(errors, errors)
                        b.push_uci(moves[i])
                    self.assertEqual(len(names), 1)
                    self.assertTrue(info)
                    print(path, names[0], *moves, info[-1], flush=True)
                finally:
                    proc.wait_for_exit()


if __name__ == "__main__":
    binaries = sys.argv[1:]
    unittest.main(argv=[sys.argv[0]], verbosity=2)
