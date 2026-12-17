#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the Polyglot path through real UCI searches with tiny books."""
import itertools
from pathlib import Path
import struct
import sys
import tempfile

import chess
import chess.polyglot

from check import UCI, require


def record(board, move, weight):
    if isinstance(move, str):
        m = chess.Move.from_uci(move)
        promotion = m.promotion - 1 if m.promotion else 0
        move = m.to_square | (m.from_square << 6) | (promotion << 12)
    return struct.pack(">QHHI", chess.polyglot.zobrist_hash(board), move, weight, 0)


def test(e, folder):
    ids = itertools.count()
    initial = chess.Board()

    def load(data, name="BookFile"):
        path = folder / f"book-{next(ids)}.bin"
        path.write_bytes(data)
        e.option(name, path)
        return e.ready()

    def probe(board=initial, expected=None, extra=""):
        move, lines = e.search("fen " + board.fen(), "depth 2" + extra)
        require(board.parse_uci(move) in board.legal_moves, move)
        searched = any(line.startswith("info depth ") for line in lines)
        # A book hit returns immediately, even if search would pick that move.
        require(searched == (expected is None), (board.fen(), expected, move, lines))
        if expected:
            require(move == expected, (move, expected))

    disabled = record(initial, "e2e4", 0)
    for mode in ("true", "false"):
        e.option("BestBookMove", mode)
        load(disabled)
        probe()
        # A disabled row, illegal move, invalid promotion and reserved bit.
        load(disabled + record(initial, "e2e5", 50) + record(initial, "e2e4q", 51)
             + record(initial, 0x831c, 52) + record(initial, "c2c3", 1))
        probe(expected="c2c3")
    # Positive weights whose sum no longer fits a 32-bit accumulator.
    load(record(initial, "g2g4", 32768) * 131072)
    probe(expected="g2g4")
    e.option("BestBookMove", "true")
    for data in (b"", b"bad", disabled + b"x"):
        require(any("Could not load" in s for s in load(data)), data)
        probe()

    # Duplicate-key range longer than the old book lookup window.
    rows = [record(initial, "b1a3", 2)] * 24 + [record(initial, "h2h4", 7)]
    load(bytes(16) + b"".join(rows) + bytes([255]) * 16)
    probe(expected="h2h4")
    probe(expected="b1a3", extra=" searchmoves b1a3 d2d4")
    probe(extra=" searchmoves d2d4")
    load(disabled)
    load(record(initial, "h2h3", 1), "BookFile2")
    probe(expected="h2h3")
    e.option("BookFile2", "<empty>")
    probe()

    for fen, encoded, expected in [
        ("4k3/8/8/8/8/8/8/4K2R w K - 0 1", "e1h1", "e1g1"),
        ("4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 2", "e5d6", "e5d6"),
        ("4k3/P7/8/8/8/8/8/4K3 w - - 0 2", "a7a8n", "a7a8n"),
        ("4k3/8/8/8/8/8/6p1/4K3 b - - 0 1", "g2g1q", "g2g1q"),
    ]:
        board = chess.Board(fen)
        load(record(board, encoded, 3))
        probe(board, expected)

    # Pinned EP is irrelevant for repetition but included by Polyglot.
    before = chess.Board("8/5p2/8/r5PK/8/8/8/4k3 b - - 0 1")
    for board, push, move in ((before.copy(), "f7f5", "h5h6"),
                              (before.mirror(), "f2f4", "h4h3")):
        history = "fen " + board.fen() + " moves " + push
        board.push_uci(push)
        require(board.has_pseudo_legal_en_passant() and not board.has_legal_en_passant(),
                board.fen())
        load(record(board, move, 1))
        for setup in ("fen " + board.fen(en_passant="fen"), history, history):
            result, lines = e.search(setup, "depth 1")
            require(result == move and not any("info depth " in s for s in lines), lines)
        e.send("flip\nflip\ngo depth 1")
        lines = e.until("bestmove ")
        require(lines[-1].split()[1] == move and not any("info depth " in s for s in lines),
                lines)
        # Removing the EP file now produces a different book key.
        probe(board)
    # A double push without a possible capturing pawn contributes no EP key.
    after = initial.copy()
    after.push_uci("e2e4")
    load(record(after, "b7b6", 1))
    result, lines = e.search("startpos moves e2e4", "depth 1")
    require(result == "b7b6" and not any("info depth " in s for s in lines), lines)

    # BookDepth follows the FEN fullmove number, independent of call order.
    late = initial.copy()
    late.fullmove_number = 2
    e.option("BookDepth", 1)
    load(record(initial, "a2a4", 1))
    probe(late)
    probe(expected="a2a4")
    probe(expected="a2a4")
    e.option("BookDepth", 255)
    _, lines = e.search("startpos moves g1f3 g8f6 f3g1 f6g8", "depth 2")
    require(any(s.startswith("info depth ") for s in lines), "repetition ignored")
    late.halfmove_clock = 99
    probe(late)
    e.option("BookFile", "<empty>")
    probe()
    print("OK Polyglot weights, invalid records, move filters, special moves, depth and history")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder, UCI(
            sys.argv[1] if len(sys.argv) > 1 else "./cerebrum", 30) as e:
        e.init()
        test(e, Path(folder))
    print("PASS")
