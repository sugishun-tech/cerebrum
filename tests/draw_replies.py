#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare immediate threefold-claim handling with an independent Syzygy WDL oracle."""
import argparse
from collections import Counter
import csv
from random import Random
import sys

import chess
import chess.syzygy
from check import UCI, require, scores


def fixtures(rng, piece, count, db):
    # A four-ply cycle, then two more plies. The attacker now chooses
    # between allowing the defender to complete the cycle a second time
    # and preserving a WDL win without allowing an immediate claim.
    seen = set()
    for _ in range(count * 200):
        b = chess.Board.empty()
        side = bool(rng.randrange(2))
        b.turn = side
        for square, p, color in zip(rng.sample(range(64), 3),
                                    (chess.KING, chess.KING, piece), (side, not side, side)):
            b.set_piece_at(square, chess.Piece(p, color))
        if not b.is_valid():
            continue
        for _ in range(2):
            moves = [m for m in b.legal_moves if not b.is_zeroing(m)]
            if not moves:
                break
            b.push(rng.choice(moves))
        if len(b.move_stack) != 2:
            continue
        forward = list(b.move_stack)
        cycle = forward + [chess.Move(m.to_square, m.from_square) for m in forward]
        for m in cycle[2:] + forward:
            if not b.is_legal(m):
                break
            b.push(m)
        if len(b.move_stack) != 6 or b.fen() in seen:
            continue
        b.push(cycle[2])
        tempting = db.probe_wdl(b) == -2 and b.can_claim_threefold_repetition()
        b.pop()
        if not tempting:
            continue
        for move in b.legal_moves:
            b.push(move)
            winning = db.probe_wdl(b) == -2 and not b.can_claim_threefold_repetition()
            b.pop()
            if winning:
                seen.add(b.fen())
                yield b, cycle[2], cycle[3], move
                break
        if len(seen) == count:
            return
    raise RuntimeError("Too few unique positions")


def classify(b, token, db):
    b.push_uci(token)
    result = ("claim" if b.can_claim_threefold_repetition() else
              "win" if db.probe_wdl(b) == -2 else "other")
    b.pop()
    return result


def run(args):
    import contextlib
    summary = Counter()
    with contextlib.ExitStack() as stack:
        db = stack.enter_context(chess.syzygy.open_tablebase(args.directory))
        players = [stack.enter_context(UCI(path, 20)) for path in (args.old, args.new)]
        with contextlib.redirect_stdout(sys.stderr):
            for player in players:
                player.init()
        out = csv.writer(sys.stdout, lineterminator="\n")
        out.writerow(["piece", "position", "tempting", "claim_reply", "wdl_alternative",
                      "old", "old_score", "old_outcome", "new", "new_score", "new_outcome"])
        rng = Random(args.seed)
        for piece in (chess.QUEEN, chess.ROOK, chess.PAWN):
            name = chess.piece_symbol(piece).upper()
            for b, trap, reply, alternative in fixtures(rng, piece, args.count, db):
                pos = "fen " + b.root().fen() + " moves " + " ".join(m.uci() for m in b.move_stack)
                row = [name, pos, trap, reply, alternative]
                for version, player in zip(("old", "new"), players):
                    best, lines = player.search(pos, "depth 4")
                    require(all("Invalid" not in s for s in lines), lines)
                    outcome = classify(b, best, db)
                    row += [best, " ".join(scores(lines)[-1]), outcome]
                    summary[name, version, outcome] += 1
                out.writerow(row)
    for key in sorted(summary):
        print(*key, summary[key], file=sys.stderr)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("old")
    parser.add_argument("new")
    parser.add_argument("directory", help="Directory containing KQvK, KRvK and KPvK .rtbw")
    parser.add_argument("--seed", type=int, default=8603754)
    parser.add_argument("--count", type=int, default=256, help="Number of tests per piece")
    run(parser.parse_args())
