#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check clock-dependent optimal play, underpromotion and full UCI lines."""
import sys
import chess
from check import UCI, require, scores


def test(engine, fen, expected, move=None):
    board = chess.Board(fen)
    best, lines = engine.search("fen " + fen, "depth 1")
    target = ("mate", str(expected)) if expected else ("cp", "0")
    require(scores(lines)[-1] == target, (fen, lines))
    if move:
        require(best == move, (fen, best, move))
    if expected:
        pv = lines[-1].split(" pv ")[1].split()
        require(pv[0] == best, lines)
        for token in pv:
            require(not board.is_fifty_moves() and not board.is_repetition(3), board.fen())
            board.push_uci(token)
        require(board.is_checkmate() and board.ply() - chess.Board(fen).ply()
                == abs(expected) * 2 - int(expected > 0), (fen, lines))


if __name__ == '__main__':
    with UCI(sys.argv[1] if len(sys.argv) > 1 else './cerebrum', 30) as e:
        e.init()
        # Queen promotion would stalemate.
        test(e, "8/1P6/8/8/8/8/8/5K1k w - - 0 1", 3, "b7b8r")
        test(e, "5k1K/8/8/8/8/8/1p6/8 b - - 99 1", 3, "b2b1r")
        # With 20..23 plies left the attacker must advance earlier,
        # increasing the forced mate distance from 56 to 60 plies.
        for clock, mate in ((0,-28), (76,-28), (77,-30), (80,-30), (81,0)):
            test(e, f"8/8/8/7k/8/7K/1P6/8 b - - {clock} 1", mate)
        print("PASS 7 KPK searches with clock boundaries and legal promotion lines")
