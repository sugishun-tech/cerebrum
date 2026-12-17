#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Probe external Syzygy files through UCI. Optional random tests need all five KXvK tables."""
import argparse
from pathlib import Path
from random import Random
import re

import chess
import chess.syzygy

from check import UCI, require


def compare(engine, table, board):
    engine.send("position fen " + board.fen())
    engine.send("d")
    report = "\n".join(engine.ready())
    for key, expected in (("WDL", table.probe_wdl(board)), ("DTZ", table.probe_dtz(board))):
        match = re.search("Tablebases " + key + r":\s+(-?\d+) \((-?\d+)\)", report)
        require(match and int(match[1]) == expected and int(match[2]) != 0,
                f"{board.fen()} expected {key} {expected}\n{report}")


def random_positions(trials):
    rng = Random(321)
    for piece in range(chess.PAWN, chess.QUEEN + 1):
        for _ in range(trials):
            white, black, square = rng.sample(range(64), 3)
            board = chess.Board.empty()
            board.set_piece_at(white, chess.Piece(chess.KING, chess.WHITE))
            board.set_piece_at(black, chess.Piece(chess.KING, chess.BLACK))
            board.set_piece_at(square, chess.Piece(piece, bool(rng.randrange(2))))
            board.turn = bool(rng.randrange(2))
            if board.is_valid():
                yield board


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine")
    parser.add_argument("directory", type=Path)
    parser.add_argument("--random", type=int, default=0, help="attempts per piece type, seed 321")
    args = parser.parse_args()
    if args.random < 0:
        parser.error("--random must be nonnegative")
    path = str(args.directory.resolve())
    with chess.syzygy.open_tablebase(path) as db, UCI(args.engine, 30) as engine:
        engine.init()
        engine.option("SyzygyPath", path)
        engine.ready()
        board = chess.Board("8/8/8/8/8/4K3/Q7/6k1 w - - 0 1")
        compare(engine, db, board)
        best, lines = engine.search("fen " + board.fen(), "depth 6")
        require(any(re.search(r"tbhits [1-9]", s) for s in lines), str(lines))
        board.push_uci(best)
        require(db.probe_wdl(board) == -2, "Lost winning result")
        print("PASS KQvK", best)
        count = 0
        for position in random_positions(args.random):
            compare(engine, db, position)
            count += 1
        if args.random:
            print(f"PASS {count} legal KXvK positions, both WDL and DTZ, seed 321")


if __name__ == "__main__":
    main()
