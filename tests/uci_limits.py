#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""UCI completion, tiny budgets and move decoding. Run with a path to Cerebrum."""
import argparse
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
            elif target is None:
                e.until("info depth ")
            else:
                # With two threads a helper can exhaust an extremely
                # small node budget before the first PV is printed.
                e.ready()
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
    e.option("nodestime", 0)
    print("OK synthetic clock below time reserve, explicit node cap retained")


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
        for plies in [0, 100]:
            cmd = "position startpos moves " + "g1f3 g8f6 f3g1 f6g8 " * (plies // 4)
            count = 20000
            batch = (cmd.strip() + "\n") * count + "isready"
            data = {a: [], b: []}
            for i in range(8):
                for e in ((a, b) if i % 2 else (b, a)):
                    t = time.monotonic_ns()
                    e.send(batch)
                    lines = e.until("readyok")
                    data[e].append((time.monotonic_ns() - t) / (count * 1000))
                    require(lines == ["readyok"], lines[:5])
            for e in (a, b):
                print(f"{e.name} {plies} plies, us/position: {statistics.median(data[e]):.3f} "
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
        small_clock(engine)
        decoder(engine, args.full)
    if args.compare:
        replay(args.engine, args.compare)
    print("PASS")
