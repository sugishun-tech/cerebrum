#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check and time Qt history updates without running the chess engine."""

import os
from pathlib import Path
import re
from statistics import median
import sys
from tempfile import TemporaryDirectory
from time import perf_counter_ns

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
if len(sys.argv) == 2:
    sys.path.insert(0, str(Path(sys.argv[1]).resolve()))
elif len(sys.argv) > 2:
    raise SystemExit("test_history.py [path/to/other/gui]")

from PyQt5.QtCore import Qt
from kifu import GREEN, Game, application, Window


def verify(window):
    game, table = window.game, window.table
    offset = int(not game.board.root().turn)
    assert table.rowCount() == (game.length + offset + 1) // 2
    for number, white, text, ply in game.notation():
        row = (ply - 1 + offset) // 2
        item = table.item(row, 1 if white else 2)
        assert table.item(row, 0).text() == str(number)
        assert item.text() == text and item.data(Qt.UserRole) == ply
        assert (item.background().color().name() == GREEN) == (ply == game.index)
        assert (item.foreground().color().name() == "#80928b") == (ply > game.index)


def check(window, game):
    window.replace(game)
    for index in (0, 1, game.length, game.length // 2, 2, game.length - 1):
        window.jump(index)
        verify(window)
    # Replace the last move without changing the number of cells or rows.
    old_move = game.future[-1]
    new_move = next(m for m in game.board.legal_moves if m != old_move)
    game.commit(new_move)
    window.refresh()
    verify(window)


def bench(window, game):
    window.replace(game)
    indices = [*range(game.length - 1, -1, -1), *range(1, game.length + 1)]
    elapsed = []
    for _ in range(8):
        start = perf_counter_ns()
        for index in indices:
            game.jump(index)
            window.redraw_list()
        elapsed.append((perf_counter_ns() - start) / (1000 * len(indices)))
        app.processEvents()
        verify(window)
    print("PASS history updates", game.length, "plies, median microseconds per step",
          round(median(elapsed[1:]), 3))


archive = Path(__file__).resolve().parents[1] / "results/v7/fish.pgn"
source = max(re.split(r"(?m)(?=^\[Event )", archive.read_text(encoding="utf8")), key=len)
with TemporaryDirectory() as tmp:
    os.environ["XDG_CONFIG_HOME"] = tmp
    app = application()
    window = Window()
    try:
        check(window, Game.parse("1. e4 e5 2. Nf3 Nf6 3. Nc3 Nc6 4. Bb5 *"))
        check(window, Game.parse('[FEN "r3k2r/8/8/8/8/8/8/R3K2R b KQkq - 0 71"]\n\n'
                                 '71... O-O 72. O-O-O Rfb8 73. Kd2 *'))
        bench(window, Game.parse(source))
    finally:
        window.close()
