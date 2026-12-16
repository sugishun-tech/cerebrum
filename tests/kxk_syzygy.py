#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Cross-check canonical KXvK positions against external Syzygy WDL+DTZ."""
import argparse
from pathlib import Path
import re

import chess
import chess.syzygy


def check(db, data, major):
    count = 0
    for x in range(4):
        for y in range(x + 1):
            a = 8 * y + x
            group = x * (x + 1) // 2 + y
            for index in range(8192):
                d = data[group * 8192 + index]
                if d == 254:
                    continue
                p, b, defend = index >> 7, (index >> 1) & 63, index & 1
                board = chess.Board.empty()
                board.set_piece_at(a, chess.Piece(chess.KING, chess.WHITE))
                board.set_piece_at(p, chess.Piece(major, chess.WHITE))
                board.set_piece_at(b, chess.Piece(chess.KING, chess.BLACK))
                board.turn = not defend
                # Capturing the only non-king piece always draws. A forced
                # mate has no intervening pawn move or capture; DTZ thus
                # equals signed DTM, except for the zero-ply terminal mate.
                expected = 0 if d == 255 else (-max(1, d) if defend else d)
                actual = db.probe_dtz(board)
                if not board.is_valid() or expected != actual:
                    raise ValueError(f"{board.fen()} DTM={d} DTZ={actual} expected={expected}")
                count += 1
    print(f"PASS K{chess.piece_symbol(major).upper()}vK: Syzygy DTZ matches {count} canonical table entries")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", help="Syzygy directory with three-man .rtbw and .rtbz files")
    parser.add_argument("--rook", action="store_true", help="test KRvK instead of KQvK")
    args = parser.parse_args()
    header = Path("build/kxk_data.h").read_text()
    values = list(map(int, re.findall(r"\d+", header.split("= {", 1)[1])))
    if len(values) != 163840:
        raise ValueError("Malformed table")
    with chess.syzygy.open_tablebase(args.directory) as db:
        if args.rook:
            check(db, values[:81920], chess.ROOK)
        else:
            check(db, values[81920:], chess.QUEEN)
