#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""UCI completion, tiny budgets and move decoding. Run with a path to Cerebrum."""
import argparse
from pathlib import Path
import chess.pgn
import re
import subprocess
import statistics
import time

import chess

from check import UCI, KNIGHT_MATE, EP_MATE, PIN, fen, positions, require
from state import display


def counted(lines):
    nodes = [int(m[1]) for line in lines if (m := re.search(r"\bnodes (\d+)", line))]
    require(nodes, lines[-5:])
    return nodes[-1]


def holds(e):
    cases = [
        ("startpos", "infinite nodes 123", "stop", 123),
        ("startpos", "ponder nodes 211", "ponderhit", 211),
        ("fen " + KNIGHT_MATE, "ponder mate 1 depth 4", "ponderhit", None),
        ("startpos", "infinite ponder nodes 1", "stop", 1),
    ]
    for threads in [1, 2]:
        e.option("Threads", threads)
        e.ready()
        for position, params, release, target in cases:
            e.send("position " + position)
            e.send("go " + params)
            if target is not None and threads == 1:
                # The reported final count must be exact even if the GUI
                # still hasn't authorized bestmove.
                while True:
                    lines = e.until("info depth ")
                    n = counted(lines)
                    require(n <= target, lines)
                    if n == target:
                        break
            else:
                # Even when helpers use up the budget immediately, a PV
                # must arrive before bestmove is released by the GUI.
                e.until("info depth ")
            if "infinite" in params:
                e.send("ponderhit")  # never a substitute for stop here
            e.ready()
            e.ready()  # UCI.until rejects any premature bestmove.
            e.send(release)
            lines = e.until("bestmove ")
            move = lines[-1].split()[1]
            require(move != "(none)" and (target is not None or move == "f7f8n"), lines)
            e.ready()
    e.option("Threads", 1)
    e.option("MultiPV", 3)
    e.ready()
    move, lines = e.search("fen " + KNIGHT_MATE, "mate 1 depth 5")
    require(move == "f7f8n" and not any(s.startswith("info depth 2 ") for s in lines), lines)
    e.option("MultiPV", 1)
    e.ready()
    for cmd in ("go depth 3", "go nodes 100", "go movetime 5"):
        p = subprocess.run([e.command, *cmd.split()], capture_output=True, text=True,
                           timeout=e.timeout, check=True)
        e.validate(p.stderr)
        require(p.stdout.count("bestmove ") == 1, p.stdout)
    print("OK delayed bestmove after limits and mate, CLI searches")


def interrupted(e):
    # A single node does not complete the root move. A legal fallback
    # should still be reported, without inventing a score or a draw.
    for threads in (1, 2, 4):
        e.option("Threads", threads)
        e.option("MultiPV", 3)
        e.option("UCI_ShowWDL", "true")
        e.ready()
        for _ in range(12):
            move, lines = e.search("startpos", "nodes 1 searchmoves e2e4")
            pv = [s for s in lines if " pv " in s]
            require(move == "e2e4" and len(pv) == 1 and pv[0].startswith("info depth 0 ")
                    and pv[0].endswith(" pv e2e4") and counted(pv) >= 1 and
                    " score " not in pv[0] and " wdl " not in pv[0], (threads, move, lines))
        # Exercise stop before the first iteration. With more time the
        # engine can finish a genuine iteration before seeing stop.
        e.send("position startpos\ngo infinite searchmoves d2d4\nstop")
        lines = e.until("bestmove ")
        require(lines[-1].split()[1] == "d2d4"
                and any(" pv d2d4" in s for s in lines), lines)
    e.option("Threads", 1)
    e.option("MultiPV", 1)
    e.option("UCI_ShowWDL", "false")
    e.ready()
    print("OK interrupted and one-node PVs across 1, 2, 4 workers")


def obvious_choices(e):
    # First game in the 0.7.0 reference match, after 108 plies.
    forced = "fen 7k/6rP/8/p2R3R/P4r1K/8/8/8 w - - 8 55"
    for position, expected in [(forced, "h4h3"), ("fen " + KNIGHT_MATE, "f7f8n"),
                               ("fen " + EP_MATE, "f5g6")]:
        e.send("ucinewgame")
        e.ready()
        move, lines = e.search(position, "wtime 10000 btime 10000")
        pv = [line for line in lines if " pv " in line]
        require(move == expected and len(pv) == 1 and pv[0].startswith("info depth 1 ")
                and " score " in pv[0], (move, pv))
    # Even with an explicit depth a managed clock can hit the pre-existing
    # 2 ms forced-move allowance first. A synthetic clock removes scheduling
    # jitter and sanitizer overhead from this check.
    e.option("nodestime", 1000)
    e.send("ucinewgame")
    e.ready()
    for position, limits in [(forced, "depth 4"), ("startpos", "depth 4 searchmoves e2e4")]:
        move, lines = e.search(position, "wtime 10000 " + limits)
        require(any(line.startswith("info depth 4 ") for line in lines), lines)
    e.option("nodestime", 0)
    print("OK timed forced moves, mates and explicit analysis limits")


def small_clock(e):
    # Synthetic time makes the test independent of scheduling and CPU speed.
    e.option("nodestime", 1000)
    e.send("ucinewgame")
    e.ready()
    move, lines = e.search("fen " + KNIGHT_MATE, "wtime 20")
    require(move == "f7f8n" and 0 < counted(lines) <= 256, lines[-5:])
    e.send("ucinewgame")
    e.ready()
    _, lines = e.search("startpos", "nodes 7 wtime 20")
    require(counted(lines) == 7, lines[-5:])
    print("OK synthetic clock below time reserve, explicit node cap retained")

    # One engine can play both sides. Each gets its own starting budget.
    e.send("ucinewgame")
    e.ready()
    for root, expected in (("startpos", 1), ("startpos moves e2e4", 1000),
                           ("startpos moves e2e4 e7e5", 1)):
        _, lines = e.search(root, "wtime 1 btime 10000 nodes 1000")
        require(counted(lines) == expected, lines[-4:])

    # Clearing evaluation data in the same game must preserve both
    # balances. Resetting either clock here would accept a new 10s budget.
    e.send("ucinewgame")
    for root in ("startpos", "startpos moves e2e4"):
        _, lines = e.search(root, "wtime 1 btime 1 nodes 1000")
        require(counted(lines) == 1, lines[-4:])
    e.option("Clear Hash")
    e.ready()
    for root in ("startpos", "startpos moves e2e4"):
        _, lines = e.search(root, "wtime 10000 btime 10000 nodes 1000")
        require(counted(lines) == 1, lines[-4:])

    # Only a ponderhit can turn a ponder into a move earning an increment.
    for flag, release, expected in (("ponder", "stop", 1), ("infinite", "stop", 1),
                                    ("ponder", "ponderhit", 1000)):
        e.send("ucinewgame")
        e.ready()
        e.send("position startpos")
        e.send(f"go {flag} wtime 1 winc 1000 nodes 1")
        e.until("info depth ")
        e.send(release)
        e.until("bestmove ")
        _, lines = e.search("startpos", "wtime 1 nodes 1000")
        require(counted(lines) == expected, (flag, release, lines[-4:]))

    # Ponder work can exceed our entire remaining clock while the
    # opponent is thinking. A correct prediction still costs zero if
    # all the work was done before the hit. Use a fresh budget of
    # 20,000 synthetic nodes and wait until the cap parks the worker.
    e.send("ucinewgame")
    e.ready()
    e.send("position startpos")
    e.send("go ponder wtime 20 nodes 21000")
    while counted(e.until("info depth ")) < 21000:
        pass
    e.send("ponderhit")
    e.until("bestmove ")
    _, lines = e.search("startpos", "wtime 20 nodes 7")
    require(counted(lines) == 7, lines[-4:])

    # Checkmate does not credit the player who cannot move.
    e.send("ucinewgame")
    e.ready()
    move, _ = e.search("fen 7k/6Q1/5K2/8/8/8/8/8 b - - 0 1", "btime 1 binc 1000")
    require(move == "(none)", move)
    _, lines = e.search("startpos moves e2e4", "btime 1 nodes 1000")
    require(counted(lines) == 1, lines[-4:])
    e.option("nodestime", 0)
    print("OK separate white/black clocks, increments only on played turns")


def decoder(e, full):
    cases = [chess.Board(s) for s in (KNIGHT_MATE, EP_MATE, PIN,
             "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1")]
    cases += [b.mirror() for b in cases]
    cases.extend(b for b, _ in positions(argparse.Namespace(seed=413, random=200 if full else 8,
                                                             all960=full)))
    total = 0
    for b in cases:
        e.mode(b.chess960)
        root = "position fen " + fen(b) + " moves "
        for m in list(b.legal_moves):
            e.send(root + m.uci())
            b.push(m)
            display(e, b)
            b.pop()
            total += 1
    for board, wrong in [(chess.Board(), ["b1c3n", "e2e4q", "e2e4p", "e1g1", "a1a1"]),
                         (chess.Board(KNIGHT_MATE), ["f7f8", "f7f8p", "f7f8k"]),
                         (chess.Board(PIN), ["g5f6"]),
                         (cases[3], ["e1h1", "e1a1"])]:
        e.mode(board.chess960)
        e.send("position fen " + fen(board))
        for bad in wrong:
            e.send("position fen " + fen(board) + " moves " + bad)
            require(any("Invalid position" in s for s in e.ready()), bad)
            display(e, board)
    print(f"OK decoded {total} legal moves across {len(cases)} positions and rejected invalid moves")


def replay(engine, baseline):
    # Measure UCI parsing and replay in a warm process, without searching.
    with UCI(engine, 30) as a, UCI(baseline, 30) as b:
        for e in (a, b):
            e.init()
        # A distinct sequence of incremental updates from a real game.
        path = Path(__file__).resolve().parents[1] / "results/v7/base.pgn"
        with path.open() as f:
            game = chess.pgn.read_game(f)
        moves = [m.uci() for m in game.mainline_moves()][:100]
        prefix = "position startpos moves "
        growing = [prefix + " ".join(moves[:n]) for n in range(1, len(moves)+1)]
        for label, lineset in [
                ("0 plies", ["position startpos moves"]),
                ("100 plies", [prefix + " ".join(["g1f3 g8f6 f3g1 f6g8"] * 25)]),
                ("growing 1-%d plies" % len(moves), growing)]:
            count = 20000
            batch = ("\n".join(lineset) + "\n") * (count // len(lineset)) + "isready"
            count = count // len(lineset) * len(lineset)
            data = {a: [], b: []}
            for i in range(8):
                for e in ((a, b) if i % 2 else (b, a)):
                    t = time.monotonic_ns()
                    e.send(batch)
                    lines = e.until("readyok")
                    data[e].append((time.monotonic_ns() - t) / (count * 1000))
                    require(lines == ["readyok"], lines[:5])
            for e in (a, b):
                print(f"{e.name} {label}, us/position: {statistics.median(data[e]):.3f} "
                      + str([round(n, 3) for n in data[e]]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", nargs="?", default="./cerebrum")
    parser.add_argument("--full", action="store_true")
    parser.add_argument("--compare", help="optionally benchmark UCI replay against another Cerebrum")
    args = parser.parse_args()
    with UCI(args.engine, 20) as engine:
        engine.init()
        holds(engine)
        interrupted(engine)
        obvious_choices(engine)
        small_clock(engine)
        decoder(engine, args.full)
    if args.compare:
        replay(args.engine, args.compare)
    print("PASS")
