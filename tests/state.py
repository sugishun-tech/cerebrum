#!/usr/bin/env python3
"""Cerebrum position roundtrips, key consistency and malformed UCI smoke tests."""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import random
import subprocess

import chess
from check import UCI, fen, positions, require, KNIGHT_MATE, EP_MATE, PIN


def display(e, expected):
    e.send("d")
    lines = e.ready()
    text = next(s[5:] for s in lines if s.startswith("Fen: "))
    key = int(next(s[4:] for s in lines if s.startswith("Key: ")), 16)
    current = chess.Board(text, chess960=expected.chess960)
    # Irrelevant EP target squares can be dropped by the engine.
    require(current.fen(en_passant="fen") == expected.fen(), f"{text} expected {expected.fen()}")
    return key


def roundtrip(e, b):
    e.mode(b.chess960)
    e.send("position fen " + fen(b))
    key = display(e, b)
    e.send("go perft 2")
    e.until("Nodes searched")
    require(key == display(e, b), f"perft changed key: {fen(b)}")
    e.send("flip")
    display(e, b.mirror())
    e.send("flip")
    require(key == display(e, b), f"double flip changed key: {fen(b)}")
    if b.move_stack:
        history = "fen " + fen(b.root()) + " moves " + " ".join(m.uci() for m in b.move_stack)
        e.send("position " + history)
        require(key == display(e, b), f"history key mismatch: {history}")
        if b.legal_moves.count() > 0:
            e.send("go depth 2")
            e.until("bestmove ")
            require(key == display(e, b), f"search changed key: {history}")


def fixtures(args):
    for b, _ in positions(args):
        yield b
    for pos, move, frc in [("8/5p2/8/r5PK/8/8/8/4k3 b - - 0 1", "f7f5", False),
                           ("8/6p1/8/R4P1k/6pp/8/8/4K3 b - - 0 1", "g7g5", False),
                           (EP_MATE, "f5g6", False), (KNIGHT_MATE, "f7f8n", False),
                           ("4k3/8/8/8/8/8/8/2RK3R w HC - 0 1", "d1c1", True),
                           ("4k3/8/8/8/8/8/8/R1K2R2 w FA - 0 1", "c1a1", True)]:
        b = chess.Board(pos, chess960=frc)
        b.push_uci(move)
        yield b
    b = chess.Board()
    for token in ["g1f3", "g8f6", "f3g1", "f6g8"] * 30:
        b.push_uci(token)
    yield b


def ep_keys(e):
    e.mode(False)
    for pos in (PIN, EP_MATE):
        board = chess.Board(pos)
        e.send("position fen " + pos)
        key = display(e, board)
        legal = board.has_legal_en_passant()
        board.ep_square = None
        e.send("position fen " + fen(board))
        require((key != display(e, board)) == legal, f"wrong EP key: {pos}")
    print("OK EP key difference only for legal captures")


def invalid_inputs(e, args):
    e.mode(False)
    e.send("position startpos")
    start = chess.Board()
    key = display(e, start)
    invalid = ["8/8/8/8/8/8/8/8 b - - 0 1", "8/8", "8/8/8/8/8/8/4k3/4K3 w - - 0 1",
               "4k3/8/8/8/8/8/8/4K3 w K - 0 1", "4k3/8/8/8/8/8/8/4K3 b - z3 0 1",
               PIN.replace("0 1", "-1 0"), PIN.replace("0 1", "5 999999999999999999999999999")]
    rng = random.Random(args.seed)
    for _ in range(args.malformed):
        board = list(chess.STARTING_BOARD_FEN)
        board[rng.randrange(len(board))] = rng.choice("@!?_09")
        invalid.append("".join(board) + " w KQkq - 0 1")
    for pos in invalid:
        e.send("position fen " + pos)
        require(any("Invalid position" in line for line in e.ready()), f"accepted {pos}")
        require(key == display(e, start), f"invalid FEN changed state: {pos}")
    for cmd in ["go depth", "go winc x", "go nodes -1", "go nodes 9999999999999999999999999",
                "go searchmoves e1e8", "go mate @", "go perft -1"]:
        e.send(cmd)
        lines = e.until("bestmove ")
        require(lines[-1] == "bestmove (none)", f"invalid go: {cmd} -> {lines}")
    e.send("setoption name " + "z" * 1024 + " value 1")
    e.send("setoption name Hash value -1")
    e.send("setoption name Threads value 0")
    e.ready()
    best, _ = e.search("startpos", "depth 3 searchmoves e2e4")
    require(best == "e2e4", "search after invalid input")
    print(f"OK malformed inputs: {len(invalid)} FEN, 7 go, 3 setoption, recovery")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", nargs="?", default="./cerebrum")
    parser.add_argument("--seed", type=int, default=2026)
    parser.add_argument("--random", type=int, default=64)
    parser.add_argument("--malformed", type=int, default=64)
    parser.add_argument("--timeout", type=float, default=20)
    parser.add_argument("--all960", action="store_true")
    args = parser.parse_args()
    require(min(args.random, args.malformed) >= 0 and args.timeout > 0, "invalid limits")
    with UCI(args.engine, args.timeout) as e:
        e.init()
        for i, board in enumerate(fixtures(args), 1):
            roundtrip(e, board)
        print(f"OK FEN, d, flip, key consistency: {i} positions")
        ep_keys(e)
        invalid_inputs(e, args)
    eof = subprocess.run([e.command], input="position startpos\ngo infinite\n",
                         text=True, capture_output=True, timeout=args.timeout)
    require(eof.returncode == 0, f"EOF during go infinite: {eof.stderr}")
    e.validate(eof.stderr)
    print("OK EOF during go infinite")
    print("PASS")


if __name__ == "__main__":
    main()
