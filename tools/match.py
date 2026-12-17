#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Paired UCI matches. Engine A points are always the measured quantity."""
from __future__ import annotations

import argparse
import concurrent.futures
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import random
import re
import select
import subprocess
import time
from contextlib import ExitStack
from multiprocessing.util import Finalize

import chess
import chess.pgn


def openings(suite):
    """Read legal non-terminal startpos continuations (one UCI line per opening)."""
    path = (Path(__file__).with_name(f"openings-{suite}.txt")
            if suite in ("train", "test", "v2", "v3", "v4") else Path(suite))
    lines = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.partition("#")[0].split()
        if not line:
            continue
        b = chess.Board()
        for token in line:
            b.push(b.parse_uci(token))
            if b.peek() == chess.Move.null() or b.is_game_over(claim_draw=True):
                raise ValueError(f"Invalid opening: {raw}")
        lines.append(" ".join(line))
    if not lines:
        raise ValueError("No openings")
    return lines


def _elo(p):
    return 400 * math.log10(p / (1 - p)) if 0 < p < 1 else None


def _kl_interval(p, n, alpha):
    """Bounded iid pair means, Chernoff inversion. No normal approximation."""
    def distance(q):
        return ((p * math.log(p / q) if p else 0)
                + ((1 - p) * math.log((1 - p) / (1 - q)) if p < 1 else 0))

    def bound(q):
        if p == q:
            return q
        inside, outside = p, q
        for _ in range(60):
            mid = (inside + outside) / 2
            if mid in (inside, outside):
                break
            if n * distance(mid) > math.log(2 / alpha):
                outside = mid
            else:
                inside = mid
        return outside
    return [bound(0.), bound(1.)]


def stats(counts, sequential=False):
    """Counts indexed by twice the points scored in a two-game opening pair."""
    if len(counts) != 5 or min(counts) < 0 or not sum(counts):
        raise ValueError("Expected five nonnegative counts, at least one pair")
    n = sum(counts)
    p = sum(i * k for i, k in enumerate(counts)) / (4 * n)
    variance = sum(k * (i / 4 - p)**2 for i, k in enumerate(counts)) / (n - 1) if n > 1 else None
    alpha = .05 / (n * (n + 1)) if sequential else .05
    ci = _kl_interval(p, n, alpha)
    return dict(pairs=n, pentanomial=list(counts), score=p, elo=_elo(p),
                score_ci95=ci, elo_ci95=[_elo(x) for x in ci],
                pair_variance=variance)


def _log_likelihood(counts, elo):
    """Profile multinomial log likelihood under a specified mean pair score.

    The Lagrange multipliers give p_i ~ count_i / (1 + t*(x_i-mean)).
    A small symmetric smoothing avoids singular maxima on empty buckets.
    """
    mean = 1 / (1 + 10 ** (-elo / 400))
    data = [(n + 1e-3, i / 4 - mean) for i, n in enumerate(counts)]
    lo, hi = -1 / (1 - mean), 1 / mean
    for _ in range(48):
        t = (lo + hi) / 2
        if sum(n * d / (1 + t * d) for n, d in data) > 0:
            lo = t
        else:
            hi = t
    return -sum(n * math.log1p(t * d) for n, d in data)


def sprt(counts, elo0, elo1, alpha=.05, beta=.05):
    """Approximate generalized sequential test on pentanomial data."""
    llr = _log_likelihood(counts, elo1) - _log_likelihood(counts, elo0)
    lower = math.log(beta / (1 - alpha))
    upper = math.log((1 - beta) / alpha)
    decision = "H0" if llr <= lower else "H1" if llr >= upper else "inconclusive"
    return dict(elo0=elo0, elo1=elo1, alpha=alpha, beta=beta, llr=llr,
                lower=lower, upper=upper, decision=decision)


def _time_control(tc):
    base, _, increment = str(tc).partition("+")
    base = int(round(float(base) * 1000))
    increment = int(round(float(increment or 0) * 1000))
    if base < 1 or increment < 0:
        raise ValueError("Time control must be positive, e.g. 10+0.1")
    return base, increment


class EngineError(Exception):
    pass


class _Engine:
    """Linux UCI transport. Time only from go to receiving bestmove."""
    def __init__(self, command, options, threads, hash_mb):
        if isinstance(command, (str, os.PathLike)):
            command = [command]
        self.proc = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     bufsize=0)
        self.buf = b""
        self.name = Path(command[0]).name
        try:
            self.send("uci")
            advertised, ranges = {}, {}
            deadline = time.monotonic() + 45
            while True:
                line = self.read(deadline)
                if line == "uciok":
                    break
                if line.startswith("id name "):
                    self.name = line[8:].strip()
                opt = re.match(r"option name (.+?) type\s", line, re.I)
                if opt:
                    name = opt[1].lower()
                    advertised[name] = opt[1]
                    bounds = re.search(r" type spin .*?min (-?\d+) max (-?\d+)", line, re.I)
                    if bounds:
                        ranges[name] = (int(bounds[1]), int(bounds[2]))
            params = {str(k).lower(): v for k, v in options.items()}
            for key, value in (("threads", threads), ("hash", hash_mb)):
                if key in params and int(params[key]) != value:
                    raise ValueError(f"Conflicting resource option: {key}")
                params[key] = value
            if "ponder" in advertised:
                params["ponder"] = False
            for name, value in params.items():
                if name not in advertised:
                    raise ValueError(f"{self.name}: no UCI option {name!r}")
                if name in ranges:
                    lo, hi = ranges[name]
                    if not lo <= int(str(value)) <= hi:
                        raise ValueError(f"{self.name}: {name} outside {lo}..{hi}")
                if isinstance(value, bool):
                    value = str(value).lower()
                self.send(f"setoption name {advertised[name]} value {value}")
            self.ready()
        except BaseException:
            self.close()
            raise

    def send(self, text):
        if "\n" in text or "\r" in text:
            raise ValueError("Embedded newline in UCI command")
        data = memoryview((text + "\n").encode())
        while data:
            written = self.proc.stdin.write(data)
            if not written:
                raise EngineError("UCI pipe closed")
            data = data[written:]

    def read(self, deadline):
        while b"\n" not in self.buf:
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self.proc.stdout], [], [], left)[0]:
                raise TimeoutError()
            block = os.read(self.proc.stdout.fileno(), 65536)
            if not block:
                raise EngineError(f"{self.name} closed stdout")
            self.buf += block
            if len(self.buf) > 1024 * 1024:
                raise EngineError("Oversized UCI line")
        line, self.buf = self.buf.split(b"\n", 1)
        return line.decode("utf-8", "replace").strip()

    def ready(self):
        self.send("isready")
        deadline = time.monotonic() + 60
        while True:
            line = self.read(deadline)
            if line == "readyok":
                return
            if re.search(r"no such option|unknown option|invalid value|option not found", line, re.I):
                raise EngineError(line)

    def play(self, command, budget):
        start = time.monotonic()
        self.send(command)
        info = {}
        while True:
            line = self.read(start + budget)
            if line.startswith("bestmove "):
                return line.split()[1], (time.monotonic() - start) * 1000, info
            if line.startswith("info ") and not line.startswith("info string"):
                for k, v in re.findall(r"\b(depth|nps|nodes|time) (\d+)", line):
                    info[k] = int(v)

    def close(self):
        try:
            self.send("quit")
            self.proc.wait(timeout=2)
        except (OSError, subprocess.TimeoutExpired, EngineError):
            self.proc.kill()
            self.proc.wait()
        finally:
            self.proc.stdin.close()
            self.proc.stdout.close()


def _game(players, a_white, opening, seed, nodes, tc, max_plies, time_ratio):
    """A full game, always starting with ucinewgame and a readiness barrier."""
    white, black = ("A", "B") if a_white else ("B", "A")
    base, inc = _time_control(tc) if tc is not None else (0, 0)
    if not math.isfinite(time_ratio) or time_ratio <= 0 or (nodes and time_ratio != 1):
        raise ValueError("time_ratio must be positive and used only with tc")
    clocks = dict(A=float(round(base * time_ratio)), B=float(base))
    increment = dict(A=round(inc * time_ratio), B=inc)
    if tc and (clocks["A"] < 1 or inc > 0 and not increment["A"]):
        raise ValueError("Scaled clock or increment rounds to zero ms")
    total = {k: dict(moves=0, depth=0, nps=0, nodes=0, ms=0., infos=0) for k in "AB"}
    board = chess.Board()
    game = chess.pgn.Game()
    game.headers.update(Event="Cerebrum paired match", Round=str(seed),
                        White=white + " " + players[white].name, Black=black + " " + players[black].name,
                        TimeControl=str(tc) if tc else "-", OpeningMoves=opening or "startpos")
    if nodes:
        game.headers["NodesPerMove"] = str(nodes)
    if tc:
        for color, key in (("White", white), ("Black", black)):
            game.headers[color + "ClockMs"] = f"{int(clocks[key])}+{increment[key]}"
        # Fractional seconds are not part of the PGN TimeControl grammar.
        if "." in str(tc) or time_ratio != 1:
            game.headers["TimeControl"] = "?"
    node = game
    for move in opening.split():
        board.push_uci(move)
        node = node.add_main_variation(board.peek())
    moves = opening.strip()
    winner = fault = ""
    termination = "ply cap"
    for player in players.values():
        player.send("ucinewgame")
        player.ready()
    for ply in range(max_plies + 1):
        end = board.outcome()
        if end:
            termination = end.termination.name.lower()
            if end.winner is not None:
                winner = white if end.winner == chess.WHITE else black
            break
        if board.is_fifty_moves() or board.is_repetition(3):
            termination = "fifty_moves" if board.is_fifty_moves() else "threefold_repetition"
            break
        if ply == max_plies:
            break
        side = white if board.turn else black
        other = black if board.turn else white
        agent = players[side]
        if nodes:
            command, budget = f"go nodes {nodes}", 300.
        else:
            command = (f"go wtime {max(1, int(clocks[white]))} btime {max(1, int(clocks[black]))}"
                       f" winc {increment[white]} binc {increment[black]}")
            budget = clocks[side] / 1000
        try:
            agent.send("position startpos" + (" moves " + moves if moves else ""))
            token, elapsed, info = agent.play(command, budget)
            if not nodes and elapsed > clocks[side]:
                raise TimeoutError()
            try:
                chosen = board.parse_uci(token)
                if not chosen:
                    raise ValueError()
            except ValueError:
                termination = "illegal move"
                fault, winner = side, other
                break
        except TimeoutError:
            termination = "watchdog" if nodes else "time forfeit"
            fault, winner = side, other
            break
        except (OSError, EngineError):
            termination = "engine failure"
            fault, winner = side, other
            break
        if not nodes:
            clocks[side] += increment[side] - elapsed
        record = total[side]
        record["moves"] += 1
        record["ms"] += elapsed
        if "depth" in info and "nps" in info:
            record["infos"] += 1
            record["depth"] += info["depth"]
            record["nps"] += info["nps"]
        record["nodes"] += info.get("nodes", 0)
        board.push(chosen)
        node = node.add_main_variation(chosen)
        moves = (moves + " " + token).strip()
    result = "1-0" if winner == white else "0-1" if winner == black else "1/2-1/2"
    game.headers["Result"] = result
    game.headers["Termination"] = ("time forfeit" if termination == "time forfeit" else
                                   "rules infraction" if fault else
                                   "adjudication" if termination == "ply cap" else "normal")
    game.headers["EndReason"] = termination
    row = dict(seed=seed, a_white=a_white, opening=opening, result=result,
               score={"A": 1., "B": 0., "": .5}[winner], fault=fault,
               termination=termination, plies=len(board.move_stack), pgn=str(game))
    for who, data in total.items():
        row[who + "_name"] = players[who].name
        row.update({who + "_" + k: v for k, v in data.items()})
    return row


class _Players:
    """An owned pair of UCI processes, opened lazily on first use."""
    def __init__(self, engine, baseline, options_a, options_b, threads, hash_mb):
        self.spec = (("A", engine, options_a), ("B", baseline, options_b))
        self.resources = threads, hash_mb
        self.players = {}
        self.stack = ExitStack()

    def close(self):
        self.players.clear()
        self.stack.close()

    def play(self, *args):
        if any(p.proc.poll() is not None for p in self.players.values()):
            self.close()
        try:
            if not self.players:
                for key, cmd, options in self.spec:
                    player = _Engine(cmd, options, *self.resources)
                    self.stack.callback(player.close)
                    self.players[key] = player
            row = _game(self.players, *args)
            # After a watchdog or an illegal reply, neither process may
            # supply delayed output to the next game.
            if row["fault"]:
                self.close()
            return row
        except BaseException:
            self.close()
            raise


def _play_pair(players, opening, seed, nodes, tc, max_plies, time_ratio, reuse):
    rows = []
    first = bool(random.Random(seed).getrandbits(1))
    for a_white in (first, not first):
        try:
            rows.append(players.play(a_white, opening, seed, nodes, tc, max_plies, time_ratio))
        finally:
            if not reuse:
                players.close()
    return rows


def pair(engine, baseline, options_a, options_b, opening, seed, threads, hash_mb,
         nodes=None, tc=None, max_plies=512, time_ratio=1.0):
    """Two games with fresh engines, the same opening and reversed colors."""
    if (nodes is None) == (tc is None) or (nodes is not None and nodes < 1):
        raise ValueError("Specify either positive nodes or tc")
    if min(threads, hash_mb, max_plies) < 1:
        raise ValueError("Invalid resource limits")
    players = _Players(engine, baseline, options_a, options_b, threads, hash_mb)
    return _play_pair(players, opening, seed, nodes, tc, max_plies, time_ratio, False)


def _init_worker(*spec):
    # Only set in the executor child. multiprocessing may use os._exit()
    # so an ordinary atexit handler is insufficient for graceful UCI quit.
    global _worker_players
    _worker_players = _Players(*spec)
    Finalize(None, _worker_players.close, exitpriority=10)


def _worker_pair(*args):
    return _play_pair(_worker_players, *args)


def _digest(path):
    import shutil
    path = shutil.which(path) or path
    h = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def _options(args):
    opts = {}
    for arg in args:
        name, sep, value = arg.partition("=")
        if not name or not sep:
            raise ValueError(f"Expected UCI name=value: {arg!r}")
        opts[name] = value
    return opts


def _pairs(args, pool):
    """Bound work in flight and consume in planned order even under SPRT."""
    rng = random.Random(args.seed)
    count = args.games // 2
    draws = (rng.sample(pool, count) if args.pairs_unique
             else (rng.choice(pool) for _ in range(count)))
    a, b = [args.engine, *args.arg_a], [args.baseline, *args.arg_b]
    opt_a, opt_b = _options(args.set_a), _options(args.set_b)
    spec = (a, b, opt_a, opt_b, args.threads, args.hash)
    limits = (args.nodes, args.tc, args.max_plies, args.time_ratio,
              getattr(args, "reuse_processes", False))
    if args.jobs == 1:
        players = _Players(*spec)
        try:
            for index, opening in enumerate(draws):
                yield _play_pair(players, opening, args.seed + index, *limits)
        finally:
            players.close()
        return

    futures = []
    with concurrent.futures.ProcessPoolExecutor(max_workers=args.jobs, initializer=_init_worker,
                                                initargs=spec) as executor:
        try:
            for index, opening in enumerate(draws):
                futures.append(executor.submit(_worker_pair, opening, args.seed + index, *limits))
                if len(futures) >= args.jobs:
                    yield futures.pop(0).result()
            while futures:
                yield futures.pop(0).result()
        finally:
            for future in futures:
                future.cancel()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--engine", default="./cerebrum", help="player A executable")
    p.add_argument("--baseline", required=True, help="player B executable")
    for side in ("a", "b"):
        p.add_argument("--arg-" + side, action="append", default=[], help="repeat e.g. --arg-a=--extended")
        p.add_argument("--set-" + side, action="append", default=[], metavar="NAME=VALUE")
    p.add_argument("--games", type=int, default=20, help="even number (cap when using SPRT)")
    p.add_argument("--threads", type=int, default=1, help="per player")
    p.add_argument("--hash", type=int, default=16, help="MiB per player")
    p.add_argument("--jobs", type=int, default=1, help="parallel boards")
    p.add_argument("--reuse-processes", action="store_true", default=argparse.SUPPRESS,
                   help="reuse a pair of engines per worker, sending ucinewgame before each game")
    limits = p.add_mutually_exclusive_group()
    limits.add_argument("--nodes", type=int, help="nodes per move instead of clock")
    limits.add_argument("--tc", help="seconds+increment in seconds, default 10+0.1")
    p.add_argument("--time-ratio", type=float, default=1.0,
                   help="A clock / B clock for both base and increment, rounded to ms")
    p.add_argument("--max-plies", type=int, default=512, help="additional plies until forced draw")
    p.add_argument("--suite", default="test", help="train, test, v2, v3, v4, or file of UCI move sequences")
    p.add_argument("--pairs-unique", action="store_true",
                   help="fixed sample without replacement, one color-reversed pair per selected position")
    p.add_argument("--seed", type=int, default=42, help="seed for opening draws and color order")
    p.add_argument("--out", default="results/match", help="output prefix")
    p.add_argument("--sprt", nargs=2, type=float, metavar=("ELO0", "ELO1"))
    p.add_argument("--force", action="store_true", help="replace outputs")
    args = p.parse_args()
    if args.games % 2 or min(args.games, args.threads, args.hash, args.jobs, args.max_plies) < 1:
        p.error("An even number of games and positive resource limits are required")
    if not math.isfinite(args.time_ratio) or args.time_ratio <= 0 or (
            args.nodes is not None and args.time_ratio != 1):
        p.error("--time-ratio must be positive and is only for clock games")
    if args.nodes is None:
        args.tc = args.tc or "10+0.1"
        _time_control(args.tc)
    elif args.nodes < 1:
        p.error("--nodes must be positive")
    if args.sprt and not (-1000 <= args.sprt[0] < args.sprt[1] <= 1000):
        p.error("Require -1000 <= ELO0 < ELO1 <= 1000")

    pool = openings(args.suite)
    if args.pairs_unique:
        if args.sprt:
            p.error("--pairs-unique requires a fixed sample and cannot use --sprt")
        if args.games // 2 > len(pool):
            p.error(f"--pairs-unique permits at most {2 * len(pool)} games with this suite")
        positions = set()
        for line in pool:
            board = chess.Board()
            for move in line.split():
                board.push_uci(move)
            if board.epd() in positions:
                p.error("--pairs-unique requires distinct final positions in the opening suite")
            positions.add(board.epd())
    paths = [Path(args.out + ext) for ext in (".csv", ".pgn", ".json")]
    paths[0].parent.mkdir(parents=True, exist_ok=True)
    if any(f.exists() for f in paths) and not args.force:
        p.error("Output exists. Change --out or use --force")
    report = dict(settings=vars(args), chess_version=chess.__version__,
                  sha256_a=_digest(args.engine), sha256_b=_digest(args.baseline),
                  sha256_openings=hashlib.sha256("\n".join(pool).encode()).hexdigest(),
                  opening_count=len(pool),
                  sampling="fixed without replacement" if args.pairs_unique else "iid with replacement")
    counts = [0] * 5
    wins, draws, losses = 0, 0, 0
    totals = {k: dict(moves=0, infos=0, ms=0., depth=0, nps=0, nodes=0, faults=0,
                      timeouts=0, failures=0, illegal=0) for k in "AB"}
    chosen, ends = set(), {}
    writer = None
    pending = _pairs(args, pool)
    with paths[0].open("w", newline="", encoding="utf-8") as csv_out, \
            paths[1].open("w", encoding="utf-8") as pgn_out:
        try:
            for games in pending:
                for game in games:
                    chosen.add(game["opening"])
                    print(game.pop("pgn"), file=pgn_out, end="\n\n")
                    if writer is None:
                        writer = csv.DictWriter(csv_out, fieldnames=list(game))
                        writer.writeheader()
                    writer.writerow(game)
                    wins += game["score"] == 1
                    draws += game["score"] == .5
                    losses += game["score"] == 0
                    end = game["termination"]
                    ends[end] = ends.get(end, 0) + 1
                    for k in totals:
                        t = totals[k]
                        t["name"] = game[k + "_name"]
                        for col in ("moves", "infos", "ms", "depth", "nps", "nodes"):
                            t[col] += game[k + "_" + col]
                        if game["fault"] == k:
                            t["faults"] += 1
                            t["timeouts"] += end in ("time forfeit", "watchdog")
                            t["illegal"] += end == "illegal move"
                            t["failures"] += end == "engine failure"
                        for col in ("depth", "nps", "ms"):
                            denominator = t["moves" if col == "ms" else "infos"]
                            t["mean_" + col] = t[col] / denominator if denominator else None
                csv_out.flush()
                pgn_out.flush()
                counts[int(2 * sum(item["score"] for item in games))] += 1
                report.update(stats(counts, sequential=bool(args.sprt)), wins=wins, draws=draws,
                              losses=losses, terminations=ends, engines=totals,
                              distinct_openings=len(chosen))
                stop = False
                if args.sprt:
                    report["sprt"] = sprt(counts, *args.sprt)
                    stop = report["sprt"]["decision"] != "inconclusive"
                report["finished"] = stop or 2 * sum(counts) >= args.games
                tmp = paths[2].with_suffix(".json.tmp")
                tmp.write_text(json.dumps(report, indent=2, allow_nan=False) + "\n", encoding="utf-8")
                tmp.replace(paths[2])
                print(f"{sum(counts)} pairs: A +{wins} ={draws} -{losses}  {report['score']:.3f}",
                      flush=True)
                if stop:
                    break
        finally:
            pending.close()
    print(json.dumps(report, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
