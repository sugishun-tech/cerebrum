#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate Kifu Chess exports against full replay of the match.py archives."""

import argparse
import csv
from pathlib import Path
import re
from statistics import median
import sys
import time

import chess.pgn
from game import Game


def replay(game):
    """Reference export from 0.6.0 for games played from startpos."""
    pgn = chess.pgn.Game.from_board(game.board)
    pgn.headers.update({"Event": "Kifu Chess", "White": "White", "Black": "Black"})
    outcome = game.outcome()
    pgn.headers["Result"] = outcome.result() if outcome else game.import_result
    return str(pgn) + "\n"


def cached(game):
    return game.pgn("White", "Black")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    archive = Path(__file__).resolve().parents[1] / "results" / "v6"
    ap.add_argument("archive", type=Path, nargs="?", default=archive)
    args = ap.parse_args()
    times = {replay: [], cached: []}
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(("match", "game", "plies", "first", "replay_us", "cached_us"))
    count = 0
    for path in sorted(args.archive.rglob("*.pgn")):
        text = path.read_text(encoding="utf-8")
        for n, source in enumerate(re.split(r"(?m)(?=^\[Event )", text.strip())[1:], 1):
            game = Game.parse(source)
            order = (cached, replay) if count % 2 else (replay, cached)
            outputs = {}
            for export in order:
                start = time.perf_counter_ns()
                result = export(game)
                times[export].append((time.perf_counter_ns() - start) / 1000)
                outputs[export] = result
            restored = Game.parse(outputs[cached])
            original = Game.parse(game.pgn("Fallback", "Fallback", keep_roster=True))
            if (outputs[replay] != outputs[cached] or restored.board.fen() != game.board.fen()
                    or game.import_result != source.split()[-1]
                    or restored.import_result != game.import_result
                    or original.import_roster != game.import_roster
                    or original.import_result != game.import_result
                    or original.board.move_stack != game.board.move_stack
                    or restored.board.move_stack != game.board.move_stack):
                raise ValueError(f"{path} game {n}: PGN export or round trip mismatch")
            writer.writerow((path.stem, n, game.length, order[0].__name__,
                             times[replay][-1], times[cached][-1]))
            count += 1
    if not count:
        ap.error("no match.py games found")
    print(f"PASS {count} byte-identical generated exports and imported roster round trips, median us "
          f"replay {median(times[replay]):.3f}, cached {median(times[cached]):.3f}",
          file=sys.stderr)


if __name__ == "__main__":
    main()
