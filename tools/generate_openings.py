#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a paired opening set. No game results or Cerebrum output used."""
import argparse
from pathlib import Path
import random

import chess
import chess.engine


# Hand-picked standard opening branches. Extend at the leaves with shallow
# MultiPV suggestions, and filter the resulting positions independently.
SEEDS = """
e4 e5 Nf3 Nc6 Bb5 a6 Bxc6
e4 e5 Nf3 Nc6 Bb5 a6 Ba4 Nf6 d3
e4 e5 Nf3 Nc6 Bb5 Nf6 d3
e4 e5 Nf3 Nc6 Bb5 d6
e4 e5 Nf3 Nc6 Bc4 Bc5 d3
e4 e5 Nf3 Nc6 Bc4 Bc5 c3 Nf6 d3
e4 e5 Nf3 Nc6 Bc4 Nf6 d4
e4 e5 Nf3 Nc6 Nc3 Nf6 Bb5
e4 e5 Nf3 Nc6 Nc3 Nf6 d4
e4 e5 Nf3 Nc6 d4 exd4 Nxd4 Nf6
e4 e5 Nf3 Nf6 d4
e4 e5 Nf3 d6 d4
e4 e5 Nc3 Nf6 Bc4
e4 e5 Nc3 Nc6 g3
e4 e5 Bc4 Nf6 d3
e4 c5 Nf3 d6 d4 cxd4 Nxd4 Nf6 Nc3 Nc6
e4 c5 Nf3 d6 d4 cxd4 Nxd4 Nf6 Nc3 e6
e4 c5 Nf3 d6 Bb5+
e4 c5 Nf3 d6 c3
e4 c5 Nf3 d6 Bc4
e4 c5 Nf3 Nc6 Bb5 e6
e4 c5 Nf3 Nc6 Bb5 d6
e4 c5 Nf3 Nc6 d4 cxd4 Nxd4 g6
e4 c5 Nf3 Nc6 d4 cxd4 Nxd4 e6
e4 c5 Nf3 e6 d4 cxd4 Nxd4 Nc6
e4 c5 Nf3 e6 c3
e4 c5 Nf3 e6 d3
e4 c5 c3 d5 exd5 Qxd5
e4 c5 Nc3 Nc6 g3
e4 c5 Nc3 d6 f4
e4 c5 g3 Nc6 Bg2
e4 e6 d4 d5 exd5 exd5
e4 e6 d4 d5 Nd2 c5
e4 e6 d4 d5 Nc3 Nf6
e4 e6 d4 d5 Nc3 dxe4
e4 e6 d4 d5 e5 c5 c3 Qb6
e4 e6 d3 d5 Nd2
e4 c6 d4 d5 exd5 cxd5 c4
e4 c6 d4 d5 exd5 cxd5 Bd3
e4 c6 d4 d5 e5 Bf5 Nc3
e4 c6 d4 d5 Nc3 dxe4 Nxe4 Nd7
e4 c6 Nf3 d5 Nc3
e4 d5 exd5 Qxd5 Nc3 Qd6
e4 d5 exd5 Nf6 d4
e4 d6 d4 Nf6 Nc3 e5
e4 g6 d4 Bg7 Nc3 d6
e4 Nf6 e5 Nd5 d4 d6 c4
d4 d5 c4 e6 Nc3 Nf6 Nf3
d4 d5 c4 e6 Nc3 Be7
d4 d5 c4 e6 Nc3 c5
d4 d5 c4 e6 Nf3 Nf6 g3
d4 d5 c4 e6 Nf3 Nf6 Bg5
d4 d5 c4 c6 cxd5 cxd5
d4 d5 c4 c6 Nf3 Nf6 e3
d4 d5 c4 c6 Nc3 Nf6 e3
d4 d5 c4 dxc4 e4
d4 d5 c4 dxc4 e3
d4 d5 c4 Nc6 Nf3
d4 d5 Nf3 Nf6 e3
d4 d5 Nf3 Nf6 Bf4
d4 d5 Bf4 c5 e3
d4 d5 Nc3 Nf6 Bf4
d4 Nf6 c4 e6 Nc3 Bb4 Nf3
d4 Nf6 c4 e6 Nc3 Bb4 Bg5
d4 Nf6 c4 e6 Nc3 Bb4 a3
d4 Nf6 c4 e6 Nf3 b6 a3
d4 Nf6 c4 e6 Nf3 b6 Nc3
d4 Nf6 c4 e6 Nf3 Bb4+
d4 Nf6 c4 e6 g3 d5 Bg2
d4 Nf6 c4 g6 Nc3 Bg7 e4 d6 f4
d4 Nf6 c4 g6 Nc3 Bg7 e4 d6 Be2
d4 Nf6 c4 g6 Nf3 Bg7 g3
d4 Nf6 c4 g6 Nc3 d5 Nf3
d4 Nf6 c4 g6 Nc3 d5 Bf4
d4 Nf6 c4 c5 d5 e6 Nf3
d4 Nf6 Nf3 e6 Bg5
d4 Nf6 Nf3 g6 Bf4
d4 f5 g3 Nf6 Bg2 e6
d4 f5 c4 Nf6 g3
c4 e5 Nc3 Nc6 g3
c4 e5 Nc3 Nf6 Nf3 Nc6 e3
c4 e5 g3 Nf6 Bg2
c4 c5 Nc3 Nf6 Nf3
c4 c5 g3 g6 Bg2
c4 Nf6 Nc3 e6 e4
c4 Nf6 Nc3 g6 g3
c4 e6 Nc3 d5 e3
c4 c6 Nf3 d5 g3
Nf3 d5 c4 e6 g3
Nf3 d5 c4 c6 g3
Nf3 d5 g3 c6 Bg2
Nf3 Nf6 g3 d5 Bg2 g6
Nf3 c5 g3 Nc6 Bg2
Nf3 c5 c4 Nc6 Nc3
g3 d5 Bg2 e5 d3
g3 c5 Bg2 Nc6 d3
b3 d5 Bb2 Nf6 e3
b3 e5 Bb2 Nc6 e3 d5
f4 d5 Nf3 Nf6 e3
""".strip().splitlines()


def prior(fresh=False, v4=False):
    ends = set()
    seen = set()
    suites = ("train", "test", "v2", "v3")
    for suffix in suites[:4 if v4 else 3 if fresh else 2]:
        path = Path(__file__).with_name(f"openings-{suffix}.txt")
        for line in path.read_text().splitlines():
            b = chess.Board()
            for move in line.partition("#")[0].split():
                b.push_uci(move)
                seen.add(b.epd())
            if b.move_stack:
                ends.add(b.epd())
    return ends, seen


def balanced(b):
    return all(len(b.pieces(piece, chess.WHITE)) == len(b.pieces(piece, chess.BLACK))
               for piece in chess.PIECE_TYPES)


def generate(sf, fresh=False, v4=False):
    sf.configure({"Threads": 1, "Hash": 16})
    rng = random.Random(70423 if v4 else 603019 if fresh else 20261217)
    ends, avoid = prior(fresh, v4)
    families = []
    for san in SEEDS:
        b = chess.Board()
        for token in san.split():
            b.push_san(token)
            if b.epd() in ends:
                break
        else:
            families.append((b, rng.choice([10, 12, 14, 16])))
    lines = []
    for _ in range(25 if v4 else 10 if fresh else 4):
        rng.shuffle(families)
        for start, length in families:
            b = start.copy()
            target = (rng.choice((12, 14, 16, 18, 20)) if v4
                      else min(16, max(length, b.ply() + 2)))
            while b.ply() < target:
                options = sf.analyse(b, chess.engine.Limit(nodes=4096), multipv=3, game=object())
                top = options[0]["score"].relative.score(mate_score=10000)
                moves = [r["pv"][0] for r in options
                         if r.get("pv") and r["score"].relative.score(mate_score=10000) >= top - 32]
                b.push(rng.choice(moves))
                if b.epd() in ends:
                    break
            else:
                if (b.epd() in avoid or b.is_check() or not balanced(b)
                        or b.is_game_over(claim_draw=True) or b.is_repetition(2)):
                    continue
                score = sf.analyse(b, chess.engine.Limit(nodes=24576), game=object())["score"].white()
                if abs(score.score(mate_score=10000)) > 60:
                    continue
                avoid.add(b.epd())
                lines.append(" ".join(m.uci() for m in b.move_stack))
                if len(lines) == (256 if v4 else 128):
                    return lines
    raise RuntimeError(f"Only {len(lines)} usable positions")


def verify(lines, fresh=False, v4=False):
    ends, avoid = prior(fresh, v4)
    expected = 256 if v4 else 128
    if len(lines) != expected:
        raise ValueError(f"Expected {expected} positions, got {len(lines)}")
    for line in lines:
        b = chess.Board()
        for token in line.split():
            if not b.push_uci(token) or b.epd() in ends or b.is_game_over(claim_draw=True):
                raise ValueError(f"Invalid continuation: {line}")
        if ((b.ply() not in (12, 14, 16, 18, 20) if v4 else not 8 <= b.ply() <= 16)
                or b.epd() in avoid or b.is_check()
                or not b.is_valid() or b.is_repetition(2) or not balanced(b)):
            raise ValueError(f"Invalid position: {line}")
        avoid.add(b.epd())


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--stockfish", help="Stockfish 19 executable. Omit to validate the supplied file.")
    group = p.add_mutually_exclusive_group()
    group.add_argument("--v4", action="store_true", help="exclude train, test, v2 and v3 starting positions")
    group.add_argument("--fresh", action="store_true", help="use the v3 seed and exclude v2 starting positions")
    p.add_argument("--path", type=Path)
    args = p.parse_args()
    if not args.path:
        suite = "v4" if args.v4 else "v3" if args.fresh else "v2"
        args.path = Path(__file__).with_name(f"openings-{suite}.txt")
    if args.stockfish:
        with chess.engine.SimpleEngine.popen_uci(args.stockfish) as sf:
            if sf.id["name"] != "Stockfish 19":
                p.error("Expected Stockfish 19")
            lines = generate(sf, args.fresh, args.v4)
        verify(lines, args.fresh, args.v4)
        args.path.write_text("# Held out for fixed paired evaluation. See docs/match.md.\n"
                             + "\n".join(lines) + "\n", encoding="ascii")
    else:
        lines = [line.partition("#")[0].strip() for line in args.path.read_text().splitlines()]
        verify([line for line in lines if line], args.fresh, args.v4)
    print(f"PASS {256 if args.v4 else 128} legal, balanced, distinct opening positions")
