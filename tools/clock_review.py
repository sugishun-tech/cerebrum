#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare paired time-control games and locate forced replies relative to changes in play."""
import argparse
from collections import Counter
import csv
from pathlib import Path
import sys

import chess
import chess.pgn


def games(path):
    with path.open(encoding="utf-8") as f:
        while (g := chess.pgn.read_game(f)) is not None:
            if g.errors:
                raise ValueError(path)
            h = g.headers
            white = h["White"].startswith("A ")
            score = {"1-0": 2, "0-1": 0, "1/2-1/2": 1}[h["Result"]]
            yield (h["OpeningMoves"], white), (score if white else 2-score), list(g.mainline_moves())


def first_forced(moves, start, side):
    board = chess.Board()
    for ply, move in enumerate(moves, 1):
        if ply > start and side == board.turn and board.legal_moves.count() == 1:
            return ply
        board.push(move)
    return 0


def paired(root, before, after):
    with (root / (after + "-turns.csv")).open() as f:
        turns = {int(r["game"]): int(r["ply"]) for r in csv.DictReader(f)
                 if r["a"] == "loss" and r["status"] == "alternative"}
    old, new = (games(root / (s + ".pgn")) for s in (before, after))
    for i, (a, b) in enumerate(zip(old, new, strict=True), 1):
        if a[0] != b[0]:
            raise ValueError(f"unmatched opening or colors at {after} #{i}")
        opening, side = a[0]
        diff = next((j for j, (x,y) in enumerate(zip(a[2], b[2]), 1) if x != y), 0)
        if not diff and a[2] != b[2]:
            raise ValueError("unexpected prefix")
        forced = first_forced(b[2], len(opening.split()), side)
        yield after, i, opening, int(side), a[1]/2, b[1]/2, diff, forced, turns.get(i, 0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--initial-only", action="store_true")
    args = parser.parse_args()
    pairs = [("baseclock", "clock"), ("oldcheck", "newcheck")]
    if not args.initial_only:
        pairs.append(("oldfinal", "newfinal"))
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow("match game opening a_white old new divergence forced loss_candidate".split())
    totals = Counter()
    for before, after in pairs:
        c = Counter()
        for row in paired(args.root, before, after):
            writer.writerow(row)
            old, new, diff, forced, mark = row[4:]
            c["games"] += 1
            c["old_score"] += old
            c["new_score"] += new
            c["changed"] += bool(diff)
            c["diverged_before_forced"] += bool(diff and (not forced or diff < forced))
            c["loss_mark"] += bool(mark)
            c["mark_before_forced"] += bool(mark and (not forced or mark < forced))
            c["mark_after_forced"] += bool(mark and forced and forced < mark)
            if mark and forced and mark == forced:
                raise ValueError("alternative at forced move")
        totals.update(c)
        print(after, dict(c), file=sys.stderr)
    print("total", dict(totals), file=sys.stderr)


if __name__ == "__main__":
    main()
