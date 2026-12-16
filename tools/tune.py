#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Bounded two-sided SPSA for integer UCI options, using color-reversed matches."""
from __future__ import annotations

import argparse
from collections import deque
import fcntl
import hashlib
import json
import math
import os
from pathlib import Path
import random
import shutil
import subprocess
from concurrent.futures import ThreadPoolExecutor
import tempfile
from dataclasses import asdict, dataclass

import chess
import match


@dataclass(frozen=True)
class Param:
    name: str
    low: int
    initial: int
    high: int
    group: str
    radius: int = 0

    @property
    def span(self):
        return self.high - self.low


def catalog(engine):
    output = subprocess.check_output([engine, "--list-params"], text=True, timeout=30)
    entries = json.loads(output)
    return [Param(e["name"], e["min"], e["default"], e["max"],
                  e["group"], e["radius"]) for e in entries if e["min"] < e["max"]]


def command(engine):
    return [engine, "--extended"]


def uci(values):
    return {"Cerebrum." + name: value for name, value in values.items()}


def toml(values):
    return "".join(f"{name} = {v}\n" for name, v in sorted(values.items()))


def choose_params(params, groups, specs):
    """--param selects explicitly; with --group it also overrides group ranges."""
    chosen = {p.name: p for p in params if p.group in groups}
    unknown = set(groups) - {p.group for p in params}
    if unknown:
        raise ValueError(f"unknown groups: {sorted(unknown)}")
    known = {p.name: p for p in params}
    if not groups and not specs:
        # Keep binary toggles and clock-only coefficients out of the default search.
        defaults = ("FutilityMargin", "ProbCutMargin", "NullBase", "LMRScale")
        chosen.update({key: known[key] for key in defaults if key in known} or known)
    for spec in specs:
        name, *limits = spec.split(":")
        if name not in known:
            raise ValueError(f"unknown parameter {name!r}. Choose from {', '.join(known)}")
        p = known[name]
        if limits:
            if len(limits) != 2:
                raise ValueError("expected NAME or NAME:MIN:MAX")
            lo, hi = map(int, limits)
            if not p.low <= lo <= p.initial <= hi <= p.high or lo >= hi:
                raise ValueError(f"range must include {p.initial} inside {p.low}..{p.high}")
            p = Param(name, lo, p.initial, hi, p.group, min(p.radius, max(1, (hi-lo)//2)))
        chosen[name] = p
    if not chosen:
        raise ValueError("no tunable parameters")
    return list(chosen.values())


def radius(p, c):
    return c * p.span if c is not None else p.radius or .10 * p.span


def perturb(params, center, k, seed, c):
    """Perturb every coordinate at once. Do not round the persistent center."""
    rng = random.Random(f"perturb:{seed}:{k}")
    plus, minus = {}, {}
    for p in params:
        x = round(center[p.name])
        d = max(1, round(radius(p, c) / (k + 1) ** .101)) * rng.choice((-1, 1))
        plus[p.name] = min(p.high, max(p.low, x + d))
        minus[p.name] = min(p.high, max(p.low, x - d))
    return plus, minus


def update(params, center, k, plus, minus, score, rate, c):
    # The signed, actual distance accounts for clipping and integer rounding.
    gain = rate * (10 / (10 + k)) ** .602
    result = {}
    for p in params:
        name = p.name
        gradient = (2 * score - 1) * 2 * radius(p, c) / (plus[name] - minus[name])
        step = max(-.25, min(.25, gain * gradient))
        result[name] = max(p.low, min(p.high, center[name] + step * p.span))
    return result


def split_openings(train_path, test_path):
    seen = {}

    def unique(lines, name):
        result = []
        for opening in lines:
            board = chess.Board()
            for move in opening.split():
                board.push_uci(move)
            key = tuple(board.fen().split()[:4])
            if key in seen:
                if seen[key] != name:
                    raise ValueError(f"training and test share a final position: {opening}")
                continue
            seen[key] = name
            result.append(opening)
        return result

    train = unique(match.openings(train_path), "train")
    test = unique(match.openings(test_path), "test")
    # Seed-independent split. Never switch a validation opening into training.
    split = max(1, len(train) // 5)
    if len(train) <= split or not test:
        raise ValueError("need disjoint train, selection and test openings")
    return {"train": train[split:], "select": train[:split], "holdout": test}


def schedule(pool, seed, stage, k, games):
    rng = random.Random(f"pair:{seed}:{stage}:{k}")
    for _ in range(games // 2):
        # Uniform independent draws over this specific suite (with replacement).
        yield rng.randrange(len(pool)), rng.getrandbits(32)


def bounded_map(executor, fn, items, jobs):
    pending = deque()
    for item in items:
        pending.append(executor.submit(fn, item))
        if len(pending) >= jobs:
            yield pending.popleft().result()
    while pending:
        yield pending.popleft().result()


def run_batch(args, executor, stage, k, games, pool, left, right):
    engine = command(args.engine)
    external = stage == "baseline"
    other = [args.baseline] if external else engine
    first, second = uci(left), {} if external else uci(right)

    def play(item):
        idx, seed = item
        pair = match.pair(engine, other, first.copy(), second.copy(), pool[idx], seed,
                          args.threads, args.hash_mb, nodes=args.nodes, tc=args.tc,
                          max_plies=args.max_plies)
        if len(pair) != 2 or {g["a_white"] for g in pair} != {True, False}:
            raise RuntimeError("incomplete color-reversed pair")
        if any(g["fault"] and g["termination"] != "time forfeit" for g in pair):
            raise RuntimeError(f"fault in {stage}, opening {idx}, seed {seed}: "
                               f"{[g['termination'] for g in pair]}")
        pair.sort(key=lambda g: not g["a_white"])
        scores = [g["score"] for g in pair]
        if not all(s in (0, .5, 1) for s in scores):
            raise RuntimeError("invalid game score")
        return ([idx, seed, *scores], [g["pgn"] for g in pair] if args.pgn else [],
                [g["fault"] for g in pair if g["fault"]])

    plan = schedule(pool, args.seed, stage, k, games)
    games_log, pgn, faults = zip(*bounded_map(executor, play, plan, args.jobs))
    bins = [0] * 5
    for _, _, a, b in games_log:
        bins[int(2 * (a + b))] += 1
    if args.pgn:
        path = args.work / f"{stage}-{k:08d}.pgn"
        atomic(path, "".join(game.rstrip() + "\n\n" for pair in pgn for game in pair))
    return {"stage": stage, "iteration": k, "A": left,
            "time_forfeits": {who: sum(f.count(who) for f in faults) for who in ("A", "B")},
            "B": args.baseline if external else right, "pairs": games_log,
            "stats": match.stats(bins)}


def encode(obj):
    return json.dumps(obj, sort_keys=True, allow_nan=False, ensure_ascii=False) + "\n"


def atomic(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile("w", dir=path.parent, encoding="utf8", delete=False) as f:
        try:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
            f.close()
            os.replace(f.name, path)
        finally:
            Path(f.name).unlink(missing_ok=True)


def digest(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def executable(value):
    path = shutil.which(value)
    if not path:
        raise ValueError(f"executable not found: {value}")
    return str(Path(path).resolve())


def run(args):
    args.engine = executable(args.engine)
    if args.baseline:
        args.baseline = executable(args.baseline)
    params = choose_params(catalog(args.engine), args.group, args.param)
    if args.nodes and any(p.group == "time" or p.name == "UncertaintyTime" for p in params):
        raise ValueError("clock-dependent parameters need --tc, e.g. --tc 10+0.1")
    if args.tc:
        match._time_control(args.tc)
    pools = split_openings(args.train_openings, args.test_openings)
    files = [args.engine, __file__, match.__file__]
    if args.baseline:
        files.append(args.baseline)
    config = {k: v for k, v in vars(args).items()
              if k not in ("output", "resume", "work", "jobs", "param", "group")}
    config.update(chess_version=chess.__version__, params=[asdict(p) for p in params], openings=pools,
                  sha256={Path(f).name + "-" + str(i): digest(f) for i, f in enumerate(files)})
    checkpoint = args.work / "state.json"
    log = args.work / "history.jsonl"
    initial = {p.name: p.initial for p in params}
    if args.resume:
        state = json.loads(checkpoint.read_text())
        if state["config"] != config:
            raise ValueError("settings, scripts, openings or binaries changed since checkpoint")
        # A killed process may have appended an uncommitted row.
        if log.stat().st_size < state["offset"]:
            raise ValueError("history is truncated")
        with log.open("r+b") as f:
            f.truncate(state["offset"])
    else:
        if args.output.exists() or checkpoint.exists() or log.exists():
            raise ValueError("existing output or run. Use --resume or a fresh --output")
        state = dict(config=config, offset=0, center=initial, best=initial, k=0,
                     stage="train", selected=None, holdout=None)
        log.touch(exist_ok=False)
        atomic(checkpoint, encode(state))

    steps = math.ceil(args.games / args.batch)
    with ThreadPoolExecutor(max_workers=args.jobs) as executor:
        while state["stage"] != "done":
            stage, k = state["stage"], state["k"]
            center = state["center"]
            if stage == "train":
                games = min(args.batch, args.games - k * args.batch)
                a, b = perturb(params, center, k, args.seed, args.radius)
                record = run_batch(args, executor, stage, k, games, pools[stage], a, b)
                state["center"] = update(params, center, k, a, b, record["stats"]["score"],
                                         args.rate, args.radius)
                state["k"] += 1
                if state["k"] % args.select_every == 0 or state["k"] == steps:
                    state["stage"] = "select"
            elif stage == "select":
                candidate = {n: round(x) for n, x in center.items()}
                record = run_batch(args, executor, stage, k, args.select_games, pools[stage],
                                   candidate, state["best"])
                if record["stats"]["score"] > .5 + args.margin:
                    state["best"] = candidate
                    state["selected"] = k
                state["stage"] = "holdout" if k == steps else "train"
            elif stage in ("holdout", "baseline"):
                record = run_batch(args, executor, stage, k, args.holdout_games,
                                   pools["holdout"], state["best"], initial)
                state[stage] = record["stats"]
                state["stage"] = "baseline" if args.baseline and stage == "holdout" else "done"
                if stage == "holdout":
                    lo, hi = record["stats"]["score_ci95"]
                    state["outcome"] = ("unchanged" if state["best"] == initial else
                                        "regression" if hi < .5 else
                                        "improvement" if lo > .5 else "inconclusive")
                    state["selection_reversal"] = state["best"] != initial and record["stats"]["score"] < .5
            else:
                raise ValueError(f"unknown checkpoint stage {stage}")
            record.update(center=state["center"], best=state["best"])
            with log.open("ab") as f:
                f.write(encode(record).encode())
                f.flush()
                os.fsync(f.fileno())
                state["offset"] = f.tell()
            atomic(checkpoint, encode(state))
            if stage != "train":
                atomic(args.output, toml(state["best"]))
            print(f"{stage:7s} {state['k']:6d}/{steps} score(A)={record['stats']['score']:.4f}",
                  flush=True)
    atomic(args.output, toml(state["best"]))
    print("held-out:", encode(state["holdout"]).rstrip())
    print("holdout vs initial:", state["outcome"])
    if state["selection_reversal"]:
        print("Warning: selection gain reversed on holdout. Possible overfitting or noise.")
    if args.baseline:
        print("vs baseline:", encode(state["baseline"]).rstrip())
    print("selected iteration:", state["selected"] or "initial", "->", args.output)


def parse_args():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--engine", default="./cerebrum")
    p.add_argument("--list", action="store_true", help="show tunable parameters, groups and bounds")
    p.add_argument("--baseline", help="also evaluate winner against external opponent on holdout")
    p.add_argument("--method", choices=["spsa"], default="spsa")
    p.add_argument("--train-openings", default="train", help="training file, first fifth reserved for selection")
    p.add_argument("--test-openings", default="test", help="independent final test file")
    p.add_argument("--group", action="append", default=[], help="repeatable parameter group")
    p.add_argument("--param", action="append", default=[], metavar="NAME[:MIN:MAX]")
    p.add_argument("--seed", type=int, default=42)
    p.add_argument("--games", type=int, default=1000, help="training games, excludes selection and holdout")
    p.add_argument("--batch", type=int, default=20, help="games per SPSA step")
    p.add_argument("--radius", type=float, help="override engine-recommended radii by a fraction of each range")
    p.add_argument("--rate", type=float, default=.05, help="initial step scale")
    p.add_argument("--select-every", type=int, default=10, help="select every N training steps and at end")
    p.add_argument("--select-games", type=int, default=40)
    p.add_argument("--margin", type=float, default=0, help="replace incumbent if score exceeds 0.5 + margin")
    p.add_argument("--holdout-games", type=int, default=100)
    p.add_argument("--threads", type=int, default=1, help="search threads per engine")
    p.add_argument("--jobs", type=int, default=1, help="concurrent pairs")
    p.add_argument("--hash-mb", type=int, default=16)
    p.add_argument("--max-plies", type=int, default=512)
    g = p.add_mutually_exclusive_group()
    g.add_argument("--nodes", type=int, help="nodes per move (default 10000)")
    g.add_argument("--tc", help="wall clock in seconds, e.g. 10+0.1")
    p.add_argument("--output", type=Path, default=Path("optimized.toml"))
    p.add_argument("--pgn", action="store_true", help="save a PGN per batch")
    p.add_argument("--resume", action="store_true")
    args = p.parse_args()
    if args.tc is None and args.nodes is None:
        args.nodes = 10000
    if not (0 < args.rate <= 1 and (args.radius is None or 0 < args.radius <= .5) and 0 <= args.margin < .5):
        p.error("invalid --rate (0,1], --radius (0,0.5] or --margin [0,0.5)")
    if any(n <= 0 or n % 2 for n in [args.games, args.batch, args.select_games, args.holdout_games]):
        p.error("game counts and --batch must be positive even integers")
    if min(args.select_every, args.jobs, args.threads, args.hash_mb, args.max_plies,
           args.nodes if args.nodes is not None else 1) < 1:
        p.error("counts must be positive")
    args.work = Path(str(args.output) + ".run")
    return args


def main():
    args = parse_args()
    if args.list:
        for p in catalog(executable(args.engine)):
            print(f"{p.group:14} {p.name:28} {p.low}..{p.high} (default {p.initial}, radius {p.radius})")
        return
    args.work.mkdir(parents=True, exist_ok=True)
    with (args.work / ".lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        run(args)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        raise SystemExit("Interrupted. Repeat with --resume to redo the incomplete batch.")
    except (ValueError, RuntimeError, OSError, match.EngineError, subprocess.SubprocessError) as exc:
        raise SystemExit(f"tune: {exc}")
