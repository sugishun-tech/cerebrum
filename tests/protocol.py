#!/usr/bin/env python3
"""Cerebrum UCI rollback, argument validation and asynchronous command tests."""
# SPDX-License-Identifier: GPL-3.0-or-later
import subprocess
import sys

import chess

from check import KNIGHT_MATE, UCI, WINNING, require, scores
from state import display


def history(e):
    # A rejected command may not alter either the board or the keys that
    # distinguish an immediate threefold claim from a second occurrence.
    cycle = "a4a5 h8g8 a5a4 g8h8 a4a5 h8g8 a5a4"
    board = chess.Board(WINNING.format(0))
    # Resume from cached raw keys even after both a partial and a rejected
    # replay. Filtered search keys would lose the earlier occurrence.
    for count in (2, 4, 5, 7):
        e.send("position fen " + board.fen() + " moves " + " ".join(cycle.split()[:count]))
        require(not any("Invalid" in line for line in e.ready()), count)
    e.send("position fen " + board.fen() + " moves " + cycle + " g8g7 g8g8")
    require(any("Invalid" in line for line in e.ready()), "cached rollback")
    for move in cycle.split():
        board.push_uci(move)
    key = display(e, board)
    long_line = "g1f3 g8f6 f3g1 f6g8 " * 51
    for invalid in ("startpos moves e2e4 e7e3",
                    "startpos moves " + long_line + "e2e4q",
                    "fen 4k3/8/8/8/8/8/8/R1K2R2 w FA - 0 1",
                    "fen 4k3/8/8/8/8/8/8/4K111 w - - 0 1",
                    "fen 4k3/8/8/8/8/8/PPPPPPPP/Q2QK3 w - - 0 1",
                    "fen 4k3/8/8/8/8/8/8/4K3 b - - 0 32768 moves e8e7"):
        e.send("position " + invalid)
        require(any("Invalid position" in s for s in e.ready()), invalid)
        require(display(e, board) == key, "changed board after " + invalid)
    e.send("go depth 4 searchmoves g8h8")
    lines = e.until("bestmove ")
    kind, score = scores(lines)[-1]
    require(kind == "cp" and abs(int(score)) <= 2, f"lost repetition: {lines[-4:]}")

    # Successful commits across the replay ring boundary still work.
    e.send("position startpos moves " + long_line + "e2e4")
    board = chess.Board()
    for move in (long_line + "e2e4").split():
        board.push_uci(move)
    display(e, board)
    # Identical prefix, appended moves, changed branch, truncated history
    # and a longer token sharing all its first four bytes.
    key = display(e, board)
    prefix = "position startpos moves " + long_line
    e.send(prefix + "e2e4q")
    require(any("Invalid" in line for line in e.ready()), "partial token")
    require(key == display(e, board), "invalid suffix committed")
    for suffix in ("e2e4", "e2e4 e7e5", "d2d4", "d2d4 d7d5", ""):
        b = chess.Board()
        for move in (long_line + suffix).split():
            b.push_uci(move)
        e.send(prefix + suffix)
        display(e, b)
    # Successive one-ply appends must rotate across slot 99 correctly.
    b = chess.Board()
    tokens = []
    for move in (long_line + "d2d4 g8f6").split():
        tokens.append(move)
        b.push_uci(move)
        e.send("position startpos moves " + " ".join(tokens))
        if len(tokens) % 33 == 0 or len(tokens) >= 204:
            display(e, b)
    # Short FEN, uppercase promotion and both standard castles.
    e.send("position fen " + " ".join(KNIGHT_MATE.split()[:4]) + " moves f7f8N")
    board = chess.Board(KNIGHT_MATE)
    board.push_uci("f7f8n")
    display(e, board)
    board = chess.Board("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1")
    e.send("position fen " + board.fen() + " moves e1g1 e8c8")
    board.push_uci("e1g1")
    board.push_uci("e8c8")
    display(e, board)
    print("OK position rollback, replay ring, repetition, promotion and castles")


def draw_reply(e):
    # In each cycle, the penultimate move leaves the defender the option
    # of restoring the initial position for the third time. On the first
    # pass the identical board and move must still lead to forced mate.
    for placement, loop in (
        ("8/1k6/8/8/8/8/8/2Q4K", "c1d2 b7b6 d2c1 b6b7"),
        ("8/k7/8/7R/7K/8/8/8", "h5h7 a7b6 h7h5 b6a7"),
        ("8/8/8/8/3k4/8/K1P5/8", "a2b1 d4e5 b1a2 e5d4"),
    ):
        initial = chess.Board(placement + " w - - 0 1")
        for mirror in (False, True):
            board = initial.mirror() if mirror else initial.copy()
            seq = [chess.Move.from_uci(s) for s in loop.split()]
            if mirror:
                seq = [chess.Move(m.from_square ^ 56, m.to_square ^ 56) for m in seq]
            setup = "fen " + board.fen() + " moves"
            for move in seq * 2:
                board.push_uci(move.uci())
            require(board.is_repetition(3), loop)
            for count in (2, 6):
                root = setup + " " + " ".join(m.uci() for m in (seq * 2)[:count])
                _, lines = e.search(root, "depth 4 searchmoves " + seq[2].uci())
                kind, score = scores(lines)[-1]
                require((kind == "mate" and int(score) > 0) if count == 2 else
                        (kind == "cp" and int(score) == 0), lines)
            best, lines = e.search(root, "depth 4")
            require(best != seq[2].uci() and scores(lines)[-1][0] == "mate", lines)

    # bench current must preserve reversible history both in the bench
    # result and when returning to normal UCI commands.
    e.send("position fen " + WINNING.format(0) +
           " moves a4a5 h8g8 a5a4 g8h8 a4a5 h8g8 a5a4")
    for cmd in ("bench 16 1 3 current depth", "go depth 4 searchmoves g8h8"):
        e.send(cmd)
        lines = e.until("bestmove ")
        require(lines[-1].split()[1] == "g8h8" and scores(lines)[-1] == ("cp", "0"), lines)
    print("OK KQvK, KRvK and KPK draw replies for both colors, bench current history")


def last_move(e):
    # Keep both the original and color-reversed cases. Even an EP target
    # that cannot be captured still constrains the last move.
    e.send("position startpos")
    initial = display(e, chess.Board())
    for pos in (
        "7k/8/8/3p1p2/4K3/8/8/8 w - - 0 1",     # two pawns check
        "7k/8/8/3p4/4K3/6n1/8/8 w - - 0 1",    # pawn and knight
        "7k/8/8/8/8/8/8/r3K2r w - - 0 1",      # opposite rooks
        "k7/8/8/3pP3/2K5/8/8/8 w - d6 17 1",   # pawn move cannot be reversible
        "k7/8/2K5/3pP3/8/8/8/8 w - d6 0 1",    # d7 already checked c6
        "k1r5/8/8/3p4/8/8/8/2K5 w - d6 0 1",   # c8 already checked c1
    ):
        b = chess.Board(pos)
        for board in (b, b.mirror()):
            line = board.fen(en_passant="fen")
            e.send("position fen " + line)
            require(any("Invalid position" in s for s in e.ready()), line)
            require(display(e, chess.Board()) == initial, line)
    for pos in (
        "k7/8/8/3pP3/2K5/8/8/8 w - d6 0 1",    # pawn check, EP evasion
        "2b4k/8/8/3pP3/6K1/8/8/8 w - d6 0 1",  # d7-d5 uncovers bishop
        "k3r3/8/8/8/1b6/8/8/4K3 w - - 1 1",    # Be7-b4 double check
    ):
        b = chess.Board(pos)
        for board in (b, b.mirror()):
            line = board.fen(en_passant="fen")
            e.send("position fen " + line)
            require(not any("Invalid position" in s for s in e.ready()), line)
            display(e, board)
    print("OK 12 impossible FENs rejected, 6 genuine checks accepted")


def notation(e):
    # Deliberately switch modes without resending the board. FEN, PV
    # and bestmove must switch together, preserving board and history.
    for side, rank in (("w", "1"), ("b", "8")):
        board = chess.Board(f"r3k2r/8/8/8/8/8/8/R3K2R {side} KQkq - 0 1")
        e.send("position fen " + board.fen())
        key = display(e, board)
        for mode, dests in ((True, "ha"), (False, "gc")):
            e.mode(mode)
            board.chess960 = mode
            require(display(e, board) == key, "variant changed key")
            for dst in dests:
                castle = f"e{rank}{dst}{rank}"
                e.send("go depth 2 searchmoves " + castle)
                lines = e.until("bestmove ")
                require(lines[-1].split()[1] == castle and any(
                        " pv " + castle in s for s in lines), lines)
    # Turning off Chess960 on an incompatible board is deferred until
    # the next position. The king can already be on its final square.
    e.mode(True)
    b = chess.Board("4k3/8/8/8/8/8/8/R1K2R2 w FA - 0 1", chess960=True)
    e.send("position fen " + b.shredder_fen())
    e.mode(False)
    e.send("go depth 1 searchmoves c1a1")
    require(e.until("bestmove ")[-1].split()[1] == "c1a1", "lost Chess960 castle")
    move, _ = e.search("fen 4k3/8/8/8/8/8/8/4K2R w K - 0 1", "depth 1 searchmoves e1g1")
    require(move == "e1g1", move)
    print("OK live Chess960 castling notation for both wings and colors")


def arguments(e):
    e.send("position startpos")
    for params in ("depth 2 searchmoves e2e4 e1e8", "perft 999",
                   "btime 1000", "ponder btime 1000", "winc 50 movestogo 40",
                   "perft 1 junk", "depth 1 wtime -oops",
                   "searchmoves e2e4 searchmoves d2d4 depth 1"):
        e.send("go " + params)
        lines = e.until("bestmove ")
        require(lines[-1] == "bestmove (none)" and
                any("Invalid go" in line for line in lines), lines)
    e.send("setoption NAME uci_showwdl VALUE TRUE")
    for name, value in (("UCI_ShowWDL", "bogus"), ("Analysis Contempt", "Bla"),
                        ("Use NNUE", "invalid")):
        e.option(name, value)
        require(any(f"Invalid value for {name}" in s for s in e.ready()), name)
    move, lines = e.search("startpos", "searchmoves d2d4 depth 2")
    require(move == "d2d4" and any(" wdl " in line for line in lines), lines)
    e.option("UCI_ShowWDL", "false")
    print("OK invalid go arguments, mixed-case options and rejected option values")


def lifecycle(e):
    # At depth one the search can finish before the reader sees the ping.
    # Unrelated commands and an out-of-sequence ponderhit must not release it.
    e.send("go infinite depth 1")
    e.until("info depth 1 ")
    for cmd in ("debug on", "debug off", "unknown-extension", "ponderhit"):
        e.send(cmd)
        e.ready()  # UCI.until raises on an unexpected bestmove.
    e.send("stop")
    e.until("bestmove ")
    e.ready()
    e.send("go ponder depth 2")
    e.until("info depth 2 ")
    e.send("debug on")
    e.ready()
    e.send("ponderhit")
    e.until("bestmove ")
    e.ready()
    for flag in ("infinite", "ponder"):
        p = subprocess.run([e.command, "go", flag, "depth", "1"],
                           capture_output=True, text=True, timeout=e.timeout, check=True)
        e.validate(p.stderr)
        require("Invalid go arguments" in p.stdout, p.stdout)
    print("OK infinite and ponder lifecycle, single-command mode terminates")


if __name__ == "__main__":
    with UCI(sys.argv[1] if len(sys.argv) > 1 else "./cerebrum", 15) as engine:
        engine.init()
        history(engine)
        draw_reply(engine)
        last_move(engine)
        notation(engine)
        arguments(engine)
        lifecycle(engine)
    print("PASS")
