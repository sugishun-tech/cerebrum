#!/usr/bin/env python3
"""Black-box UCI and move generation tests. See tests/README.md."""
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
import contextlib
from pathlib import Path
import queue
import random
import re
import shutil
import subprocess
import tempfile
import threading
import time

import chess


def require(value, msg):
    if not value:
        raise AssertionError(msg)


class UCI:
    """Use a deadline for every command, even for engines flooding stdout."""
    def __init__(self, command, timeout):
        self.command = str(Path(shutil.which(command) or command).resolve())
        self.timeout = timeout
        self.incoming = queue.Queue()
        self.options = {}
        self.chess960 = False

    def __enter__(self):
        self.err = tempfile.TemporaryFile(mode="w+t", errors="replace")
        self.process = subprocess.Popen(
            [self.command], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=self.err, text=True, errors="replace")
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()
        return self

    def _read(self):
        for line in self.process.stdout:
            self.incoming.put(line.strip())
        self.incoming.put(None)

    def __exit__(self, typ, val, tb):
        try:
            if self.process.poll() is None:
                self.send("quit")
            self.process.wait(timeout=self.timeout)
            self.reader.join(timeout=self.timeout)
            if typ is None:
                rest = []
                while not self.incoming.empty():
                    line = self.incoming.get_nowait()
                    if line is not None:
                        self.validate(line)
                        rest.append(line)
                require(self.process.returncode == 0, f"exit {self.process.returncode} {rest[-10:]}")
        except (BrokenPipeError, subprocess.TimeoutExpired):
            if typ is None:
                raise
        finally:
            if self.process.poll() is None:
                self.process.kill()
                self.process.wait()
            self.process.stdin.close()
            self.process.stdout.close()
            with self.err as stream:
                stream.seek(0)
                messages = stream.read()
            if messages:
                print(f"{self.name if hasattr(self, 'name') else self.command} stderr: {messages[-2048:]}")
                self.validate(messages)

    def send(self, line):
        self.last = line
        self.process.stdin.write(line + "\n")
        self.process.stdin.flush()

    def validate(self, line):
        require(not re.search(r"runtime error:|Sanitizer:|^Assertion .*failed", line), line)

    def until(self, token):
        lines = []
        end = time.monotonic() + self.timeout
        while True:
            try:
                remain = end - time.monotonic()
                if remain <= 0:
                    raise queue.Empty()
                line = self.incoming.get(timeout=remain)
            except queue.Empty:
                raise TimeoutError(f"{self.command} {self.last} awaiting {token}: {lines[-6:]}") from None
            require(line is not None, f"EOF {self.command} {self.last}: {lines[-12:]}")
            self.validate(line)
            lines.append(line)
            if line.startswith(token):
                return lines
            require(not line.startswith("bestmove "), f"unexpected {line} waiting for {token}")

    def ready(self):
        self.send("isready")
        return self.until("readyok")

    def init(self):
        self.send("uci")
        lines = self.until("uciok")
        require(any(s.startswith("id author ") for s in lines), "missing author")
        self.name = next(s[8:] for s in lines if s.startswith("id name "))
        for line in lines:
            if line.startswith("option name "):
                name, spec = line[12:].split(" type ", 1)
                require(name not in self.options, f"duplicate option {name}")
                self.options[name] = spec
        print(f"{self.name}: {len(self.options)} UCI options", flush=True)
        for name in ("Hash", "Threads", "Clear Hash", "MultiPV", "Ponder", "UCI_Chess960"):
            require(name in self.options, f"missing option: {name}")
        self.option("Threads", 1)
        self.option("Hash", 16)
        self.option("Clear Hash")
        self.send("ucinewgame")
        self.ready()

    def option(self, name, value=None):
        self.send("setoption name " + name + (f" value {value}" if value is not None else ""))

    def mode(self, chess960):
        if self.chess960 != chess960:
            self.option("UCI_Chess960", str(chess960).lower())
            self.chess960 = chess960
            self.ready()

    def divide(self, board, depth):
        self.mode(board.chess960)
        self.send("position fen " + fen(board))
        self.send(f"go perft {depth}")
        lines = self.until("Nodes searched")
        total = None
        out = {}
        for line in lines:
            if m := re.fullmatch(r"([a-h][1-8][a-h][1-8][qrbn]?):\s*(\d+)", line):
                require(m[1] not in out, "duplicate root move " + line)
                out[m[1]] = int(m[2])
            if m := re.fullmatch(r"Nodes searched\s*:\s*(\d+)", line):
                total = int(m[1])
        require(total == sum(out.values()), f"incomplete divide: {lines[-8:]}")
        return out

    def search(self, position, params, answer=None):
        self.send("position " + position)
        self.send("go " + params)
        if answer:
            # The engine must answer isready while thinking and not release a move yet.
            self.ready()
            self.send(answer)
        lines = self.until("bestmove ")
        return lines[-1].split()[1], lines[:-1]


def fen(board):
    return board.fen(shredder=board.chess960, en_passant="fen")


def oracle(board, depth):
    result = {}
    for move in board.legal_moves:
        board.push(move)
        if depth == 1:
            result[move.uci()] = 1
        elif depth == 2:
            result[move.uci()] = board.legal_moves.count()
        else:
            result[move.uci()] = sum(oracle(board, depth - 1).values())
        board.pop()
    return result


KIWI = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"
PIN = "8/8/8/r4pPK/8/8/8/4k3 w - f6 0 1"
EP_MATE = "8/5K2/7p/R4Ppk/6pp/8/8/8 w - g6 0 1"
KNIGHT_MATE = "6br/5Ppk/6pp/8/8/8/8/K7 w - - 0 1"
BASIC_MATE = "k7/8/1K6/8/8/8/8/7R w - - 0 1"
WINNING = "7k/8/8/8/Q7/8/8/1K6 w - - {} 1"


def positions(args):
    for pos in (chess.STARTING_FEN, KIWI, PIN, EP_MATE, KNIGHT_MATE,
                "8/P7/8/8/8/8/7p/k4K2 w - - 0 1",
                "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
                "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8"):
        yield chess.Board(pos), 3
    # FRC castling where a king or rook stays put, swaps squares, or is pinned.
    for pos in ("4k3/8/8/8/8/8/8/R1K2R2 w FA - 0 1",
                "4k3/8/8/8/8/8/8/2RK3R w HC - 0 1",
                "4k3/8/8/8/8/8/8/rRK4R w HB - 0 1",
                "1r4kr/8/8/8/8/8/8/4K3 b hb - 0 1"):
        yield chess.Board(pos, chess960=True), 3
    rng = random.Random(args.seed)
    for i in range(args.random):
        b = chess.Board.from_chess960_pos(rng.randrange(960)) if i % 2 else chess.Board()
        for _ in range(rng.randrange(1, 101)):
            moves = list(b.legal_moves)
            if not moves:
                break
            b.push(rng.choice(moves))
        yield b, 2
    if args.all960:
        for i in range(960):
            yield chess.Board.from_chess960_pos(i), 2


def perft(engines, args):
    total = 0
    for n, (board, depth) in enumerate(positions(args), 1):
        require(board.is_valid(), fen(board))
        expected = oracle(board, depth)
        for e in engines:
            actual = e.divide(board, depth)
            diff = sorted(set(expected.items()) ^ set(actual.items()))
            require(not diff, f"{e.name} {fen(board)} depth {depth} divide difference: {diff}")
        total += sum(expected.values())
    for e in engines:
        e.mode(False)
        for pos, depth, target in [(chess.STARTING_FEN, 5, 4865609), (KIWI, 4, 4085603)]:
            actual = sum(e.divide(chess.Board(pos), depth).values())
            require(actual == target, f"{e.name} {pos} perft {depth} got {actual}, expected {target}")
    print(f"OK perft: {n} python-chess divide comparisons ({total} leaf nodes), start/5, kiwipete/4", flush=True)


def scores(lines):
    return re.findall(r"\bscore (cp|mate) (-?\d+)", "\n".join(lines))


def tactics(e):
    e.send("ucinewgame")
    e.ready()
    for pos, target in [(BASIC_MATE, "h1h8"), (EP_MATE, "f5g6"), (KNIGHT_MATE, "f7f8n")]:
        board = chess.Board(pos)
        move, lines = e.search("fen " + pos, "mate 1")
        board.push_uci(move)
        require(move == target and board.is_checkmate() and ("mate", "1") in scores(lines),
                f"mate {pos}: got {move}, expected {target} {lines[-5:]}")
    move, _ = e.search("fen 4k3/8/8/3q4/8/8/8/3RK3 w - - 0 1", "depth 6")
    require(move == "d1d5", "missed hanging queen: " + move)
    print("OK tactics: rook mate, en passant mate, knight underpromotion mate, queen capture", flush=True)


def draws(e):
    for pos, score in [("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", ("cp", "0")),
                       ("7k/6Q1/6K1/8/8/8/8/8 b - - 0 1", ("mate", "0"))]:
        move, lines = e.search("fen " + pos, "depth 4")
        require(move in ("(none)", "0000") and score in scores(lines), f"terminal {move} {lines[-4:]}")
    # Test detection one ply *after* the root, not the GUI's job of claiming a draw.
    fixtures = [(WINNING.format(i), "a4a5") for i in (99, 149)]
    cycle = "a4a5 h8g8 a5a4 g8h8 a4a5 h8g8 a5a4"
    fixtures.append((WINNING.format(0) + " moves " + cycle, "g8h8"))
    for pos, only in fixtures:
        e.send("ucinewgame")
        e.ready()
        move, lines = e.search("fen " + pos, "depth 5 searchmoves " + only)
        result = scores(lines)
        require(move == only and result and result[-1][0] == "cp" and abs(int(result[-1][1])) <= 2,
                f"draw {pos} {move} {lines[-4:]}")
    print("OK terminal & draw scores: mate, stalemate, 100/150 halfmoves, third occurrence", flush=True)


def clock_units(e):
    e.mode(False)
    e.option("nodestime", 1000)
    e.send("ucinewgame")
    e.ready()
    _, lines = e.search("startpos", "depth 8")
    require(any("depth 8 " in line for line in lines), f"depth under nodestime {lines[-2:]}")
    _, lines = e.search("startpos", "movetime 10")
    counts = [int(v) for v in re.findall(r"\bnodes (\d+)", "\n".join(lines))]
    require(counts and 9900 <= counts[-1] <= 10500, f"movetime to nodes {lines[-2:]}")
    e.option("nodestime", 0)
    e.send("ucinewgame")
    e.ready()
    _, lines = e.search("fen 7k/5Kp1/8/8/3BQ3/8/8/8 w - - 0 1", "depth 1 searchmoves d4e5")
    require(scores(lines)[-1] == ("cp", "0"), f"pinned-pawn stalemate {lines[-2:]}")
    print("OK nodestime depth, movetime and pinned-pawn stalemate", flush=True)


def frc_castle(e):
    e.mode(True)
    for pos, move in [("4k3/8/8/8/8/8/8/R1K2R2 w FA - 0 1", "c1a1"),
                      ("4k3/8/8/8/8/8/8/2RK3R w HC - 0 1", "d1c1"),
                      ("1r4kr/8/8/8/8/8/8/4K3 b hb - 0 1", "g8h8")]:
        board = chess.Board(pos, chess960=True)
        best, _ = e.search("fen " + pos, f"depth 3 searchmoves {move}")
        require(best == move, f"FRC castle {move} -> {best}")
        board.push_uci(move)
        reply, _ = e.search(f"fen {pos} moves {move}", "depth 3")
        board.push_uci(reply)
    e.mode(False)
    print("OK Chess960: stationary king, swapping rook and king, black castle", flush=True)


def protocol(e, args):
    e.send("ucinewgame")
    e.option("MultiPV", 3)
    wdl = "UCI_ShowWDL" in e.options
    if wdl:
        e.option("UCI_ShowWDL", "true")
    e.ready()
    _, lines = e.search("startpos", "depth 5")
    roots = {}
    for line in lines:
        if " multipv " not in line or " pv " not in line:
            continue
        pv = line.split(" pv ", 1)[1].split()
        board = chess.Board()
        for move in pv:
            board.push_uci(move)
        if " depth 5 " in line:
            roots[int(line.split(" multipv ")[1].split()[0])] = pv[0]
            if wdl:
                values = list(map(int, line.split(" wdl ")[1].split()[:3]))
                require(len(values) == 3 and min(values) >= 0 and sum(values) == 1000, line)
    require(set(roots) == {1, 2, 3} and len(set(roots.values())) == 3, f"multipv: {lines[-5:]}")
    e.option("MultiPV", 1)
    if wdl:
        e.option("UCI_ShowWDL", "false")
    e.option("Ponder", "true")
    e.ready()
    board = chess.Board()
    board.push_uci("e2e4")
    board.push_uci("e7e5")
    root = "startpos moves e2e4 e7e5"
    for params in ("nodes 4096", "movetime 30", "wtime 1000 btime 1000 winc 10 binc 10 movestogo 20",
                   "depth 4 searchmoves f1c4 d2d4"):
        move, lines = e.search(root, params)
        require(chess.Move.from_uci(move) in board.legal_moves, f"illegal move: {move}")
        if "searchmoves" in params:
            require(move in ("f1c4", "d2d4"), f"searchmoves: {move}")
    for n in range(args.stress):
        if n % 4 == 0:
            e.option("Threads", 2 if n % 8 == 0 else 1)
            e.option("Hash", 8 if n % 8 == 0 else 16)
            e.ready()
        params, answer = [("infinite", "stop"), ("ponder depth 3", "ponderhit"),
                          ("ponder", "stop"), ("infinite", "stop")][n % 4]
        move, _ = e.search(root, params, answer)
        require(chess.Move.from_uci(move) in board.legal_moves, f"{params}: {move}")
        e.ready()
    print(f"OK UCI: MultiPV, limits, searchmoves, {args.stress} stop/ponder cycles, WDL {'tested' if wdl else 'unavailable'}", flush=True)


def fuzz(e, args):
    """Randomized, reproducible sequences of valid GUI commands."""
    rng = random.Random(args.seed + 1)
    e.option("Threads", 1)
    e.ready()
    counts = [0, 0]
    for i in range(args.fuzz):
        board = chess.Board.from_chess960_pos(rng.randrange(960)) if i % 2 else chess.Board()
        e.mode(board.chess960)
        if rng.randrange(5) == 0:
            e.send("ucinewgame")
            e.ready()
        start = fen(board)
        seq = []
        for _ in range(rng.randrange(1, 160)):
            moves = list(board.legal_moves)
            if not moves or board.is_game_over():
                break
            move = rng.choice(moves)
            board.push(move)
            seq.append(move.uci())
        history = "fen " + start + " moves " + " ".join(seq)
        root = history if rng.randrange(2) else "fen " + fen(board)
        moves = sorted(m.uci() for m in board.legal_moves)
        if not moves or rng.randrange(2) == 0:
            e.send("position " + root)
            e.send("go perft 2")
            lines = e.until("Nodes searched")
            observed = {m[1]: int(m[2]) for line in lines
                        if (m := re.fullmatch(r"(\S+):\s*(\d+)", line))}
            require(observed == oracle(board, 2), f"fuzz divide #{i} {root}")
            counts[0] += 1
        else:
            allowed = rng.sample(moves, min(rng.randrange(1, 6), len(moves)))
            params = rng.choice(["depth 4", "nodes 512", "depth 2"]) + " searchmoves " + " ".join(allowed)
            chosen, lines = e.search(root, params)
            require(chosen in allowed, f"fuzz #{i}: {root} {params} -> {chosen}")
            for line in lines:
                if " pv " in line:
                    test = board.copy(stack=False)
                    for move in line.split(" pv ", 1)[1].split():
                        require(chess.Move.from_uci(move) in test.legal_moves, f"PV #{i}: {root} -> {line}")
                        test.push_uci(move)
            counts[1] += 1
    print(f"OK random UCI sequences: {counts[0]} divide, {counts[1]} restricted searches", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", nargs="?", default="./cerebrum")
    parser.add_argument("--reference")
    parser.add_argument("--strict-options", action="store_true")
    parser.add_argument("--random", type=int, default=24, help="random positions, alternating standard and FRC")
    parser.add_argument("--seed", type=int, default=2026)
    parser.add_argument("--stress", type=int, default=8, help="stop and ponder cycles")
    parser.add_argument("--fuzz", type=int, default=0, help="number of generated valid UCI command sequences")
    parser.add_argument("--all960", action="store_true")
    parser.add_argument("--timeout", type=float, default=20, help="seconds per command")
    args = parser.parse_args()
    if args.strict_options and not args.reference:
        parser.error("--strict-options needs --reference")
    if min(args.stress, args.random, args.fuzz) < 0 or args.timeout <= 0:
        parser.error("invalid test limits")
    print(f"python-chess {chess.__version__}, seed {args.seed}, random {args.random}, all960 {args.all960}", flush=True)
    with contextlib.ExitStack() as pool:
        e = pool.enter_context(UCI(args.engine, args.timeout))
        e.init()
        engines = [e]
        if args.reference:
            ref = pool.enter_context(UCI(args.reference, args.timeout))
            ref.init()
            engines.append(ref)
            for key in sorted(e.options.keys() | ref.options.keys()):
                if e.options.get(key) != ref.options.get(key):
                    print(f"option diff {key}: engine={e.options.get(key)!r} reference={ref.options.get(key)!r}")
            if args.strict_options:
                require(e.options == ref.options, "option metadata differs")
        perft(engines, args)
        tactics(e)
        draws(e)
        clock_units(e)
        frc_castle(e)
        protocol(e, args)
        if args.fuzz:
            fuzz(e, args)
    print("PASS")


if __name__ == "__main__":
    main()
