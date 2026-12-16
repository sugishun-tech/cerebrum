#!/usr/bin/env python3
"""Compare raw NNUE internal integer scores with the official reference."""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from collections import Counter
import random
import re

import chess
from check import UCI, positions, fen, require


RAW = re.compile(r"NNUE evaluation\s+([+-]?\d+) \(side to move, internal units\)")
FINAL = re.compile(r"Final evaluation\s+([+-]?\d+\.\d+) \(white side\)")


def evaluation(engine, position, final):
    engine.send("position " + position)
    engine.send("eval")
    trace = "\n".join(engine.ready())
    raw = RAW.search(trace)
    require(raw is not None, f"{engine.name}: missing raw NNUE evaluation for {position}\n{trace[-400:]}")
    if not final:
        return int(raw[1])
    score = FINAL.search(trace)
    require(score is not None, f"{engine.name}: missing final evaluation\n{trace[-400:]}")
    return int(raw[1]), float(score[1])


def game_history(board):
    start = board.root()
    seq = " ".join(m.uci() for m in board.move_stack)
    return "fen " + fen(start) + " moves " + seq


def low_material(seed):
    # Legal subsets of the initial material to fill sparse buckets.
    rng = random.Random(seed)
    for count in range(2, 33):
        for _ in range(2):
            b = chess.Board()
            remove = [sq for sq in chess.SQUARES if b.piece_type_at(sq) not in (None, chess.KING)]
            for sq in rng.sample(remove, 32 - count):
                b.remove_piece_at(sq)
            b.castling_rights = b.clean_castling_rights()
            b.turn = rng.choice([chess.WHITE, chess.BLACK])
            if b.is_valid() and not b.is_check():
                yield b


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine")
    parser.add_argument("reference")
    parser.add_argument("--timeout", type=float, default=20)
    parser.add_argument("--random", type=int, default=128)
    parser.add_argument("--seed", type=int, default=2026)
    parser.add_argument("--all960", action="store_true")
    parser.add_argument("--final", action="store_true", help="also compare rounded final evaluations")
    args = parser.parse_args()
    require(args.random >= 0 and args.timeout > 0, "invalid limits")
    print(f"python-chess {chess.__version__}, seed {args.seed}, random {args.random}, all960 {args.all960}, final {args.final}")
    with UCI(args.engine, args.timeout) as candidate, UCI(args.reference, args.timeout) as reference:
        for e in [candidate, reference]:
            e.init()
        buckets = Counter()
        history = failed = 0
        boards = [board for board, _ in positions(args)]
        boards.extend(low_material(args.seed))
        for b in boards:
            if b.is_check():
                continue
            require(b.is_valid(), fen(b))
            for e in [candidate, reference]:
                e.mode(b.chess960)
            position = "fen " + fen(b)
            value = evaluation(reference, position, args.final)
            buckets[(len(b.piece_map()) - 1) // 4] += 1
            inputs = [position]
            if b.move_stack:
                inputs.append(game_history(b))
                history += 1
            for command in inputs:
                tested = evaluation(candidate, command, args.final)
                if tested != value:
                    failed += 1
                    if failed <= 10:
                        print(f"expected {value}, got {tested} on {command} (960={b.chess960})")
        count = sum(buckets.values())
        print(f"positions={count}, position+history={history}, mismatches={failed}/{count+history}")
        print("samples by bucket", sorted(buckets.items()))
        require(len(buckets) == 8, "missing material bucket")
        require(not failed, "NNUE output mismatch")
    print("PASS")


if __name__ == "__main__":
    main()
