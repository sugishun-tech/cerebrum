#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Regressions for special moves, castling rights, and drawn material."""
import argparse
from pathlib import Path
import re
from tempfile import TemporaryDirectory

import chess

from check import UCI, WINNING, fen, oracle, positions, require, scores
from state import display


def castling_positions(full):
    """Expose the rook and king paths hidden behind the Chess960 pawns."""
    for king in range(chess.B1, chess.G1 + 1):
        for rook in range(8):
            if rook == king:
                continue
            for enemy in range(64 if full else 8):
                if enemy in (rook, king, chess.B8):
                    continue
                b = chess.Board.empty(chess960=True)
                b.set_piece_at(king, chess.Piece(chess.KING, chess.WHITE))
                b.set_piece_at(rook, chess.Piece(chess.ROOK, chess.WHITE))
                b.set_piece_at(enemy, chess.Piece(chess.KING, chess.BLACK))
                # A missing check flag would allow illegal knight replies.
                b.set_piece_at(chess.B8, chess.Piece(chess.KNIGHT, chess.BLACK))
                b.castling_rights = chess.BB_SQUARES[rook]
                if b.is_valid():
                    yield b
                    yield b.mirror()


def check_castling(e, full):
    tested = 0
    for b in castling_positions(full):
        got = e.divide(b, 2)
        expected = oracle(b, 2)
        require(got == expected, f"{fen(b)}: {sorted(got.items() ^ expected.items())}")
        tested += 1
    print(f"OK Chess960 king/rook paths and legal replies in {tested} positions")


def check_rights(e):
    e.mode(True)
    # The inner rook is eligible in one position, the outer in the other.
    # Once the king moves the difference disappears.
    keys, after = [], []
    for right in ("H", "E"):
        b = chess.Board(f"2k5/8/8/8/8/8/8/1K2R2R w {right} - 0 1", chess960=True)
        root = "position fen " + fen(b)
        e.send(root)
        keys.append(display(e, b))
        require(e.divide(b, 2) == oracle(b, 2), f"wrong rook for {right}")
        b.push_uci("b1b2")
        e.send(root + " moves b1b2")
        after.append(display(e, b))
        e.send("position fen " + fen(b))
        require(after[-1] == display(e, b), f"rights persisted after {right}")
    require(keys[0] != keys[1] and after[0] == after[1], "castling rights hash")
    print("OK file-specific Chess960 rights and incremental key")


def check_draws(e):
    e.mode(False)
    b = chess.Board(WINNING.format(255))
    e.send("position fen " + fen(b) + " moves a4a5")
    b.push_uci("a4a5")
    display(e, b)
    e.send("flip")
    display(e, b.mirror())
    e.send("flip")
    display(e, b)
    for setup in (
        "4k3/8/8/8/8/8/8/4K3",
        "4k3/8/8/8/8/8/8/1N2K3",
        "4k3/8/8/8/8/8/8/2B1K3",
        "4kb2/8/8/8/8/8/8/2B1K3",
    ):
        b = chess.Board(setup + " w - - 0 1")
        require(b.is_valid() and b.is_insufficient_material(), fen(b))
        chosen, lines = e.search("fen " + fen(b), "depth 3")
        results = scores(lines)
        require(chess.Move.from_uci(chosen) in b.legal_moves and results
                and results[-1][0] == "cp" and abs(int(results[-1][1])) <= 2,
                f"dead position: {fen(b)} {lines[-3:]}")
    print("OK halfmove clock 255→256 and four insufficient material cases")


def check_syzygy_fallback(e):
    """A failed lazy DTZ load must preserve WDL for both colors."""
    e.mode(False)
    with TemporaryDirectory() as tmp:
        # Tiny synthetic KQvK table. Its two constant WDL streams give
        # opposite scores, used only for the winning position below.
        wdl = bytes.fromhex("71 e8 23 5d 31 00 ee 66 55 00 80 04 80 00")
        Path(tmp, "KQvK.rtbw").write_bytes(wdl.ljust(80, b"\x00"))
        dtz = Path(tmp, "KQvK.rtbz")
        dtz.write_bytes(bytes(80))
        e.option("SyzygyPath", tmp)
        e.ready()
        dtz.unlink()  # unavailable after discovery, before lazy loading
        board = chess.Board("8/8/8/8/8/4K3/Q7/6k1 w - - 0 1")
        for b in (board, board, board.mirror(), board):
            e.send("position fen " + fen(b))
            e.send("d")
            report = "\n".join(e.ready())
            require(re.search(r"Tablebases WDL:\s+2 \(1\)", report), report)
            require(re.search(r"Tablebases DTZ:\s+0 \(0\)", report), report)
        e.send("ucinewgame")
        e.ready()
        _, lines = e.search("fen " + fen(board), "depth 2")
        require(any(re.search(r"tbhits [1-9]", line) for line in lines), lines)
        e.option("SyzygyPath", "<empty>")
        e.ready()
    print("OK independent WDL fallback after DTZ load failure")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("engine", nargs="?", default="./cerebrum")
    p.add_argument("--full", action="store_true", help="try the opposing king on all ranks")
    p.add_argument("--corpus", action="store_true", help="emit test FENs for move_validity.c")
    args = p.parse_args()
    if args.corpus:
        fixtures = argparse.Namespace(seed=9274, random=2500, all960=True)
        for b, _ in positions(fixtures):
            print(fen(b))
        for b in castling_positions(True):
            print(fen(b))
        return
    with UCI(args.engine, 20) as e:
        e.init()
        check_castling(e, args.full)
        check_rights(e)
        check_draws(e)
        check_syzygy_fallback(e)


if __name__ == "__main__":
    main()
