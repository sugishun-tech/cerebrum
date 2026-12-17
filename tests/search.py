#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Node-limited searches, horizon draws and three-man mating lines."""
import csv
from pathlib import Path
import re
import sys
import chess
from check import UCI, require, scores, EP_MATE, KNIGHT_MATE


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


def forcing_lines(engine):
    # The third position is from the 0.5.0 vs Stockfish 19 match,
    # game 27. Nb6+ is both a check and a queen fork. Losing material
    # on b6 does not price the open a-file.
    cases = [
        ("4k1r1/8/8/8/8/3N2qp/4n2P/5R1K w - - 0 1", 1,
         "d3f4 g3g1 f1g1 g8g1"),
        ("r1b1k2r/p4pp1/2pP4/2b5/3q2n1/1P4Pp/P1PNB2P/1RBQ1R1K w kq - 3 18", 1,
         "e2f3 d4g1 f1g1 g4f2"),
        ("1k1r3r/pp1q4/6p1/P3Qnn1/2N5/2P2B1p/1P5P/2R2R1K b - - 0 31", 2,
         "b8a8 c4b6 a7b6 a5b6"),
    ]
    for fen, depth, line in cases:
        for mirror in (False, True):
            b = chess.Board(fen)
            moves = [chess.Move.from_uci(m) for m in line.split()]
            if mirror:
                b = b.mirror()
                moves = [chess.Move(m.from_square ^ 56, m.to_square ^ 56) for m in moves]
            engine.send("ucinewgame")
            engine.ready()
            _, info = engine.search("fen " + b.fen(),
                                    f"depth {depth} searchmoves {moves[0].uci()}")
            pv = info[-1].split(" pv ")[1].split()
            require(pv[:len(moves)] == [m.uci() for m in moves], info)
            for m in pv:
                b.push_uci(m)
            if depth == 1:
                require(b.is_checkmate() and scores(info)[-1] == ("mate", "-2"), info)
    print("OK queen sacrifice, smothered mate and checking knight fork in both orientations")


def match_tactics(engine):
    # Fixed-node regression targets from the archived games. The position
    # is loaded without prior searches. These are not uniqueness claims.
    cases = [
        # v7/base #35: step away before Qxd5+ and the Ne7+ fork.
        ("5rk1/2R3bp/pBNp1n2/1p1P1q2/4pp2/5P2/PP4PP/3Q2K1 b - - 1 26", 40000, "Kh8"),
        # v7/base #58 and #123: attack the queen, exploit the exposed king.
        ("2r3k1/3q2b1/3rp2p/1p1n1ppP/p2P2P1/2PQ4/1PBB1P2/R3R1K1 b - - 0 30", 8000, "Nb4"),
        ("2rq1k2/pp2np2/2n1p3/1N1pr3/P2p1N1P/7B/1PPQ4/2Kb2R1 w - - 0 20", 8000, "Nxe6+"),
        # dev/base #4 and #33: attack h7, save the queen from Rxd4.
        ("2rq1rk1/1b3ppp/pp1bp3/n2p4/P2P1B1P/2PBPN2/4QPP1/R4RK1 w - - 1 16", 52000, "Bxh7+"),
        ("r3kb1r/pp3pp1/2n1p1b1/2p3Pp/3qpB2/2N2P1P/PPP1Q1B1/2KR3R b kq - 1 15", 13000, "Qb4"),
        # sf #82: deflect the queen, then take the d5 rook.
        ("1r4k1/4bpp1/p2q3p/3r4/4RP2/1P1p1Q1P/P2B1PK1/3R4 w - - 4 29", 13000, "Rxe7"),
        # fresh #13, #36, #82: passed pawn, defend, set up Nb3+.
        ("3r1bk1/p1r4b/1qpnPp1p/5N1Q/4B1P1/3P4/PP5P/R4R1K w - - 5 28", 13000, "e7"),
        ("1n2r3/p3pk2/4qpp1/2R4p/5B1P/3Q2P1/P3PP2/6K1 b - - 0 34", 13000, "Nc6"),
        ("5rk1/pQ2Bppb/1nn1p3/3pP2B/q1pP3P/P1P5/2PKNPP1/2R5 b - - 2 23", 13000, "Na5"),
    ]
    for fen, nodes, expected in cases:
        b = chess.Board(fen)
        engine.send("ucinewgame")
        engine.ready()
        move, info = engine.search("fen " + fen, f"nodes {nodes}")
        require(move == b.parse_san(expected).uci(), (fen, expected, move, info[-2:]))
    print(f"OK {len(cases)} independent tactical decisions from wins and losses")


def quick_mates(engine):
    # Final positions before checkmate in v7/base #19, #29, #149, #150.
    # Accept every legal mate, including alternative promotions.
    cases = [
        "B7/R7/6kB/6P1/6P1/7p/7K/4q3 w - - 0 42",
        "6Q1/8/8/2k5/7K/1Q6/8/8 w - - 5 81",
        "8/2P5/8/4p3/6P1/3Q3p/R6K/4k3 w - - 3 59",
        "8/8/3b2p1/7p/7P/4kp2/2bp4/6K1 b - - 5 83",
        EP_MATE, KNIGHT_MATE,
    ]
    for fen in cases:
        b = chess.Board(fen)
        for board in (b, b.mirror()):
            engine.send("ucinewgame")
            engine.ready()
            move, info = engine.search("fen " + board.fen(), "nodes 8")
            board.push_uci(move)
            require(board.is_checkmate() and " nodes 8 " in info[-1], (fen, move, info))
            board.pop()
    # A restricted root must never return a mate outside searchmoves.
    move, _ = engine.search("fen " + cases[0], "nodes 2 searchmoves a7a6 h6g7")
    require(move in ("a7a6", "h6g7"), move)
    print("OK 12 mates within 8 nodes and root move restrictions")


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
        forcing_lines(uci)
        match_tactics(uci)
        quick_mates(uci)
        draws(uci)
        endings(uci)
        multipv(uci)
    print("PASS")
