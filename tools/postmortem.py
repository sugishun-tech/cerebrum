#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Find one candidate turning point per decisive match.py game with Stockfish.

    python3 tools/postmortem.py ../sf19 results/v4/fixed-sf.pgn > turns.csv
    python3 tools/postmortem.py ../sf19 results/v4/fixed-sf.pgn --games 8 --verify 600000

    python3 tools/postmortem.py ./cerebrum-native results/v4/fixed-sf.pgn --replay turns.csv

Only moves played by the losing side after the preset opening are eligible.
Screen all positions in order (warm TT within a game). Reanalyse the strongest
apparent swings with a cleared TT, first unrestricted, then forcing the actual
and suggested moves separately with equal budgets. All searches include game
history. Scores in the CSV are side-to-move scores at the decision, i.e. from
the loser's perspective. A mate is M+N or M-N, other values are centipawns.
Use the last PV without a lower/upper bound, which may precede the node limit.
The bounded ranking tanh(cp/130), mate mapped to +/-1, downweights swings
between positions already clearly lost. It is not a win probability.

The highest positive verified difference is a diagnostic lead, not proof
of causality or a unique losing move. Check the game continuation too.
No board mistake is attributed to a forfeit. The job count affects neither
the output order nor the thread count (one thread per engine, Hash 16 MiB).

--replay uses any UCI engine to revisit the decisions (fixed-node PGN only).
The warm run repeats searches for the losing side from the end of the preset
opening, following the recorded line even when the engine prefers a different
move. The cold run searches just that turn after ucinewgame. Compare the two
to diagnose cache and move-history effects. A changed answer is not a win.
"""
import argparse
import csv
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from dataclasses import dataclass
import hashlib
import math
from pathlib import Path
from queue import SimpleQueue
import sys
import time

import chess
import chess.pgn

from match import _Engine


@dataclass
class Line:
    score: str
    value: float
    depth: int
    nodes: int
    pv: list

    def fields(self, prefix, board):
        return {prefix: self.pv[0].uci(), prefix + '_score': self.score,
                prefix + '_depth': self.depth, prefix + '_nodes': self.nodes,
                prefix + '_pv': board.variation_san(self.pv[:10])}


def position(engine, moves, reset):
    if reset:
        engine.send('ucinewgame')
        engine.ready()
    command = 'position startpos'
    if moves:
        command += ' moves ' + ' '.join(m.uci() for m in moves)
    engine.send(command)


def search(engine, moves, nodes, *, reset=True, force=None):
    position(engine, moves, reset)
    engine.send(f'go nodes {nodes}' + (f' searchmoves {force.uci()}' if force else ''))
    deadline = time.monotonic() + 120
    last = None
    while True:
        line = engine.read(deadline)
        if line.startswith('bestmove '):
            break
        if (line.startswith('info depth ') and ' pv ' in line and ' score ' in line
                and 'bound ' not in line):
            last = line
    if not last:
        raise ValueError(f'No unbounded PV at ply {len(moves) + 1}')
    words = last.split()
    idx = words.index('score')
    kind, n = words[idx + 1], int(words[idx + 2])
    if kind == 'mate':
        score, value = f'M{n:+}', 1.0 if n > 0 else -1.0
    elif kind == 'cp':
        score, value = str(n), math.tanh(n / 130)
    else:
        raise ValueError(f'Unknown score: {last}')
    pv = [chess.Move.from_uci(s) for s in words[words.index('pv') + 1:]]
    if not pv or (force and pv[0] != force):
        raise ValueError(f'Unexpected PV: {last}')
    return Line(score, value, int(words[2]), int(words[words.index('nodes') + 1]), pv)


def examine(engine, game, args):
    h, moves = game.headers, list(game.mainline_moves())
    loser = h['Result'] == '0-1'
    a_white = h['White'].startswith('A ')
    name = 'A' if a_white == loser else 'B'
    row = dict(round=h['Round'], result=h['Result'], a='loss' if name == 'A' else 'win',
               loser=name, color='white' if loser else 'black', reason=h['EndReason'])
    if h['EndReason'] in {'time forfeit', 'watchdog', 'engine failure', 'illegal move'}:
        return dict(row, status='forfeit')
    opening = h['OpeningMoves']
    start = 0 if opening == 'startpos' else len(opening.split())
    if game.board().fen() != chess.STARTING_FEN or (
            start and opening.split() != [m.uci() for m in moves[:start]]):
        raise ValueError('Expected a match.py PGN with matching opening from startpos')

    # An evaluation after a move is from the opposite side; negate to compare.
    # Exclude the final position: the winner made the final checkmating move.
    board = game.board()
    swings = []
    has_choice = False
    for i, move in enumerate(moves):
        if i >= start:
            current = search(engine, moves[:i], args.scan, reset=i == start)
            if has_choice:
                swings.append((previous.value + current.value, i - 1))
            previous = current
            has_choice = board.turn == loser and board.legal_moves.count() > 1
        board.push(move)

    best = dict(row, status='no_choice' if not swings else 'no_gain')
    best_gain = 0.
    for _, i in sorted(swings, key=lambda item: -item[0])[:args.candidates]:
        history = moves[:i]
        free = search(engine, history, args.verify)
        if free.pv[0] == moves[i]:
            continue
        actual = search(engine, history, args.verify, force=moves[i])
        other = search(engine, history, args.verify, force=free.pv[0])
        gain = other.value - actual.value
        if gain <= best_gain:
            continue
        best_gain = gain
        b = game.board()
        for move in history:
            b.push(move)
        best = dict(row, status='alternative', ply=i + 1, fen=b.fen(),
                    game_line=b.variation_san(moves[i:i + 10]), gain=round(gain, 6),
                    **actual.fields('played', b), **other.fields('alternative', b),
                    **free.fields('free', b))
    return best


def decisive(args):
    for path in args.pgn:
        with path.open(encoding='utf-8') as f:
            number = 0
            while (game := chess.pgn.read_game(f)) is not None:
                number += 1
                if game.errors or game.headers['Result'] == '*':
                    raise ValueError(f'Invalid or unfinished game {path} #{number}')
                if game.headers['Result'] == '1/2-1/2':
                    continue
                if not args.games or number in args.games:
                    yield path.name, number, game


def replay(engine, game, row):
    h = game.headers
    moves = list(game.mainline_moves())
    budget = int(h.get('NodesPerMove', '0'))
    if budget < 1:
        raise ValueError('--replay requires a fixed-node match')
    start = 0 if h['OpeningMoves'] == 'startpos' else len(h['OpeningMoves'].split())
    target = int(row['ply']) - 1
    first = start + (target - start) % 2
    check = game.board()
    for move in moves[:target]:
        check.push(move)
    if (row['round'] != h['Round'] or row['result'] != h['Result']
            or not first <= target < len(moves) or check.fen() != row['fen']
            or moves[target].uci() != row['played']):
        raise ValueError(f"Mismatched PGN and CSV at game {row['game']}")
    changed = 0
    for i in range(first, target + 1, 2):
        position(engine, moves[:i], i == first)
        warm, _, wi = engine.play(f'go nodes {budget}', 120)
        if i < target and warm != moves[i].uci():
            changed += 1
    position(engine, moves[:target], True)
    cold, _, ci = engine.play(f'go nodes {budget}', 120)
    if any(chess.Move.from_uci(m) not in check.legal_moves for m in (warm, cold)):
        raise ValueError('Illegal replay choice')
    item = {key: row[key] for key in ('round', 'a', 'color', 'ply', 'played', 'alternative')}
    return dict(item, nodes=budget, prior=(target - first) // 2, changed=changed,
                warm=warm, warm_depth=wi.get('depth'), cold=cold, cold_depth=ci.get('depth'))


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('engine', type=Path, help='path to Stockfish, or an engine to replay')
    ap.add_argument('pgn', nargs='+', type=Path)
    ap.add_argument('--jobs', type=int, default=1)
    ap.add_argument('--games', type=lambda s: {int(i) for i in s.split(',')},
                    help='one-based comma-separated PGN indices, including draws in numbering')
    ap.add_argument('--scan', type=int, default=6000, help='nodes per ply for screening')
    ap.add_argument('--verify', type=int, default=90000, help='nodes per verification search')
    ap.add_argument('--candidates', type=int, default=4, help='number of plies to recheck')
    ap.add_argument('--replay', type=Path, help='turns CSV from a previous run')
    ap.add_argument('--set', action='append', metavar='NAME=VALUE', default=[],
                    help='repeatable --set parameter for the Cerebrum CLI in replay mode')
    args = ap.parse_args()
    if min(args.jobs, args.scan, args.verify, args.candidates) < 1:
        ap.error('limits must be positive')
    if args.set and not args.replay:
        ap.error('--set requires --replay')
    if any('=' not in s or any(c.isspace() for c in s) for s in args.set):
        ap.error('expected --set NAME=VALUE without whitespace')
    command = [str(args.engine.resolve())]
    for option in args.set:
        command += ['--set', option]
    if len({path.name for path in args.pgn}) != len(args.pgn):
        ap.error('PGN basenames must be distinct')
    digest = hashlib.sha256()
    with args.engine.open('rb') as f:
        while block := f.read(1 << 20):
            digest.update(block)
    sha = digest.hexdigest()
    columns = ('pgn game round result a loser color reason status ply fen game_line gain'.split()
               + [prefix + suffix for prefix in ['played', 'alternative', 'free']
                  for suffix in ['', '_score', '_depth', '_nodes', '_pv']]
               + 'scan verify candidates engine sha256'.split())
    if args.replay:
        columns = ('pgn game round a color ply played alternative nodes prior changed '
                   'warm warm_depth cold cold_depth settings engine sha256').split()
        turns = {}
        with args.replay.open(encoding='utf-8') as f:
            for row in csv.DictReader(f):
                key = (row['pgn'], int(row['game']))
                if key in turns:
                    ap.error(f'duplicate replay game {key}')
                turns[key] = row
    writer = csv.DictWriter(sys.stdout, fieldnames=columns, lineterminator='\n')
    writer.writeheader()
    engines = SimpleQueue()

    def run(task):
        filename, index, game = task
        engine = engines.get()
        try:
            if args.replay:
                row = turns.get((filename, index))
                if not row or row['status'] != 'alternative':
                    return None
                result = dict(replay(engine, game, row), settings=' '.join(args.set))
            else:
                result = dict(examine(engine, game, args), scan=args.scan,
                              verify=args.verify, candidates=args.candidates)
            return dict(pgn=filename, game=index, **result, engine=engine.name, sha256=sha)
        finally:
            engines.put(engine)

    with ExitStack() as stack:
        for _ in range(args.jobs):
            engine = _Engine(command, {}, 1, 16)
            stack.callback(engine.close)
            engines.put(engine)
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            for row in pool.map(run, decisive(args)):
                if row is not None:
                    writer.writerow(row)
                    sys.stdout.flush()


if __name__ == '__main__':
    main()
