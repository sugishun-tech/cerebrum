#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure positions with a forced reply or a mate in one under a game clock."""
import argparse
from contextlib import ExitStack
import csv
import sys

import chess.pgn

from match import _Engine


def cases(path):
    with path.open() as f:
        n = 0
        while (game := chess.pgn.read_game(f)) is not None:
            n += 1
            if game.errors:
                raise ValueError(n)
            b = game.board()
            start = len(game.headers["OpeningMoves"].split())
            forced = False
            for i, move in enumerate(game.mainline_moves()):
                if not forced and i >= start and b.legal_moves.count() == 1:
                    yield n, "forced", b.copy(stack=False)
                    forced = True
                b.push(move)
            if b.is_checkmate():
                b.pop()
                if b.legal_moves.count() > 1:
                    yield n, "mate", b.copy(stack=False)


if __name__ == "__main__":
    from pathlib import Path
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("pgn", type=Path)
    ap.add_argument("old")
    ap.add_argument("new")
    args = ap.parse_args()
    out = csv.writer(sys.stdout, lineterminator="\n")
    out.writerow("game kind fen engine move correct depth nodes wall_us".split())
    with ExitStack() as cleanup:
        engines = []
        for path in [args.old, args.new]:
            e = _Engine(path, {}, 1, 16)
            cleanup.callback(e.close)
            engines.append(e)
        for i, (number, kind, b) in enumerate(cases(args.pgn)):
            for e in engines[::(-1)**i]:
                e.send("ucinewgame")
                e.ready()
                e.send("position fen " + b.fen())
                e.ready()
                token, ms, info = e.play("go wtime 1000 btime 1000 winc 10 binc 10", 30)
                b.push_uci(token)
                correct = kind == "forced" or b.is_checkmate()
                b.pop()
                out.writerow((number, kind, b.fen(), e.name, token, int(correct),
                              info.get("depth"), info.get("nodes"), round(ms*1000, 2)))
