#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the earliest winning zeroing move, not mate, to Syzygy DTZ."""
import argparse
from pathlib import Path
import re
import chess
import chess.syzygy


def check(db):
    header = Path("build/kpk_data.h").read_text()
    values = list(map(int, re.findall(r"(\d+),", header.split("progress[] = {")[1])))
    if len(values) != 196608:
        raise ValueError("Malformed table")
    # Each smaller winning horizon records the cost in extra plies to mate.
    # The minimum feasible horizon is the distance to forcing a pawn move.
    for entry in map(int, re.findall(r"(\d+),", header.split("};")[0])):
        index = entry >> 14
        values[index] = min(values[index], entry & 16383)
    count = 0
    for i, packed in enumerate(values):
        a, b, defend = i & 63, (i >> 6) & 63, (i >> 12) & 1
        pawn = (6 - (i >> 15)) * 8 + ((i >> 13) & 3)
        board = chess.Board.empty()
        board.set_piece_at(a, chess.Piece(chess.KING, chess.WHITE))
        board.set_piece_at(pawn, chess.Piece(chess.PAWN, chess.WHITE))
        board.set_piece_at(b, chess.Piece(chess.KING, chess.BLACK))
        board.turn = not defend
        if (len({a, b, pawn}) == 3 and board.is_valid()) != ((packed & 127) != 126):
            raise ValueError(f"Invalid status: {board.fen()}")
        if (packed & 127) == 126:
            continue
        expected = (packed >> 7) * (-1 if defend else 1)
        actual = db.probe_dtz(board)
        if expected != actual:
            raise ValueError(f"{board.fen()} expected {expected}, Syzygy DTZ {actual}")
        count += 1
    print(f"PASS KPvK: Syzygy DTZ matches {count} legal canonical entries")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", help="Syzygy directory with three-man .rtbw and .rtbz files")
    args = parser.parse_args()
    with chess.syzygy.open_tablebase(args.directory) as db:
        check(db)
