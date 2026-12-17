#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Node-limited searches, horizon draws and three-man mating lines."""
import csv
from pathlib import Path
import re
import sys
import chess
from check import UCI, require, scores


def node_limits(engine):
    cases = ("startpos", "startpos moves e2e4 c7c5 g1f3 d7d6 d2d4 c5d4 f3d4 g8f6 b1c3 a7a6")
    limits = (1, 2, 3, 10, 20, 67, 511, 1024, 4097, 36552)
    for case in cases:
        b = chess.Board()
        for move in case.split()[2:]:
            b.push_uci(move)
        for n in limits:
            move, lines = engine.search(case, f"nodes {n}")
            counts = [int(m[1]) for line in lines if (m := re.search(r"\bnodes (\d+)", line))]
            require(counts and counts[-1] == n and max(counts) == n, (case, n, lines[-2:]))
            require(chess.Move.from_uci(move) in b.legal_moves, (case, n, move))
    print(f"OK exact single-thread node budgets in {len(cases)*len(limits)} searches")


def horizon(engine):
    # Capturing the rook with a queen traps the king, but the rook
    # promotion leaves an escape and wins. Both are in the capture stage.
    fen = "k1r5/1P6/8/1K6/8/8/8/8 b - - 0 1"
    board = chess.Board(fen)
    board.push_uci("a8a7")
    board.push_uci("b7c8q")
    require(board.is_stalemate(), board)
    _, lines = engine.search("fen " + fen, "depth 1 searchmoves a8a7")
    require(scores(lines)[-1] == ("mate", "-5") and "pv a8a7 b7c8r" in lines[-1], lines)
    # Stop just as iteration 2 enters its first child.
    engine.send("ucinewgame")
    engine.ready()
    _, lines = engine.search("startpos", "nodes 21")
    pv = [line for line in lines if ' pv ' in line]
    require(len(pv) >= 2 and pv[-1].startswith("info depth 1 ") and
            " nodes 21 " in pv[-1] and "bound" not in pv[-1], pv)
    print("OK capture underpromotion at the horizon and interrupted root depth")


def contact_check(engine):
    # From the paired match. A queen sacrifice opens the c5-g1 diagonal
    # and forces the rook to smother its own king. Check both orientations.
    fen = "r1b1k2r/p4pp1/2pP4/2b5/3q2n1/1P4Pp/P1PNB2P/1RBQ1R1K w kq - 3 18"
    b = chess.Board(fen)
    for token in ("e2f3", "d4g1", "f1g1", "g4f2"):
        b.push_uci(token)
    require(b.is_checkmate(), b)
    for case, defense in [(fen, "e2g4"), (chess.Board(fen).mirror().fen(), "e7g5")]:
        engine.send("ucinewgame")
        engine.ready()
        move, lines = engine.search("fen " + case, "nodes 6500")
        require(move == defense, (case, defense, move, lines[-2:]))
    print("OK defended contact check and smothered mate, both colors")


def draws(engine):
    for piece in "np":
        fen = f"7k/5K{piece}1/8/8/3BQ3/8/8/8 w - - 0 1"
        b = chess.Board(fen)
        b.push_uci("d4e5")
        require(b.is_stalemate(), b)
        _, lines = engine.search("fen " + fen, "depth 1 searchmoves d4e5")
        require(scores(lines)[-1] == ("cp", "0"), lines)
    for half, target in ((95, ("mate", "3")), (96, ("cp", "0"))):
        _, lines = engine.search(f"fen 8/8/2Q1K3/8/7k/8/8/8 w - - {half} 1", "depth 1")
        require(scores(lines)[-1] == target, lines)
    for fen in ("k7/8/K7/P7/8/8/8/8 w - - 0 1", "8/8/8/8/7p/7k/8/7K b - - 0 1"):
        _, lines = engine.search("fen " + fen, "depth 1")
        require(scores(lines)[-1] == ("cp", "0"), lines)
    print("OK pinned piece stalemates, mate on halfmove 100, KPK corner draws")


def endings(engine):
    with (Path(__file__).parents[1] / "tools/kqvk.csv").open() as f:
        cases = list(csv.reader(f))
    for fen, expected, plies in cases:
        move, lines = engine.search("fen " + fen, "depth 1")
        require(move == expected and scores(lines)[-1] == ("mate", str((int(plies)+1)//2)), lines)
        pv = lines[-1].split(" pv ")[1].split()
        board = chess.Board(fen)
        for m in pv:
            board.push_uci(m)
        require(len(pv) == int(plies) and board.is_checkmate(), lines)
    print(f"OK {len(cases)} unique shortest KQvK moves and complete legal mating lines")


def multipv(engine):
    engine.option("MultiPV", 5)
    for case in ("startpos", "startpos moves c2c4 b7b6", "startpos moves b1c3 d7d5"):
        move, lines = engine.search(case, "depth 9")
        seen = set()
        for line in lines:
            if " pv " not in line:
                continue
            b = chess.Board()
            for m in case.split()[2:]:
                b.push_uci(m)
            pv = line.split(" pv ")[1].split()
            for m in pv:
                b.push_uci(m)
            if line.startswith("info depth 9 "):
                seen.add(pv[0])
        require(len(seen) == 5 and move in seen, lines[-5:])
    engine.option("MultiPV", 1)
    print("OK 3 MultiPV searches with legal continuations")


if __name__ == "__main__":
    with UCI(sys.argv[1] if len(sys.argv) > 1 else "./cerebrum", 30) as uci:
        uci.init()
        node_limits(uci)
        horizon(uci)
        contact_check(uci)
        draws(uci)
        endings(uci)
        multipv(uci)
    print("PASS")
