#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Trace iterative deepening at fixed-node turning points with original history.

Use postmortem.py --replay for the per-game summary. This companion tool
keeps the intermediate lower/upper bounds as well as the completed scores.
"""
import argparse
import csv
import hashlib
from pathlib import Path
import sys
import time

import chess
import chess.pgn

from match import _Engine
from postmortem import position


def trace(engine, game, turn):
    moves = list(game.mainline_moves())
    target = int(turn['ply']) - 1
    opening = game.headers['OpeningMoves']
    start = 0 if opening == 'startpos' else len(opening.split())
    nodes = int(game.headers['NodesPerMove'])
    board = game.board()
    for m in moves[:target]:
        board.push(m)
    if (game.errors or not 0 <= start <= target < len(moves)
            or turn['fen'] != board.fen() or moves[target].uci() != turn['played']
            or game.headers['Round'] != turn['round'] or nodes < 1):
        raise ValueError('Mismatched PGN and turning point')
    first = start + (target - start) % 2
    for i in range(first, target, 2):
        position(engine, moves[:i], i == first)
        engine.play(f'go nodes {nodes}', 120)
    position(engine, moves[:target], first == target)
    engine.send(f'go nodes {nodes}')
    deadline = time.monotonic() + 120
    rows = []
    while True:
        msg = engine.read(deadline)
        if msg.startswith('bestmove '):
            move = board.parse_uci(msg.split()[1])
            break
        if not (msg.startswith('info depth ') and ' pv ' in msg and ' score ' in msg):
            continue
        w = msg.split()
        i = w.index('score')
        bound = next((k for k in ('upperbound', 'lowerbound') if k in w), 'exact')
        line = [chess.Move.from_uci(s) for s in w[w.index('pv') + 1:]]
        rows.append(dict(depth=w[2], nodes=w[w.index('nodes') + 1],
                         unit=w[i+1], score=w[i+2], bound=bound,
                         pv=board.variation_san(line[:10])))
    if not rows:
        raise ValueError('Engine produced no scored lines')
    for row in rows:
        yield dict(game=turn['game'], ply=turn['ply'], limit=nodes, **row, bestmove=move.uci())


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('pgn', type=Path)
    ap.add_argument('turns', type=Path)
    ap.add_argument('engines', type=Path, nargs='+')
    ap.add_argument('--games', type=lambda s: set(map(int, s.split(','))))
    args = ap.parse_args()
    with args.turns.open(encoding='utf-8') as f:
        turns = {int(r['game']): r for r in csv.DictReader(f)
                 if r['pgn'] == args.pgn.name and r['status'] == 'alternative'
                 and (not args.games or int(r['game']) in args.games)}
    if not turns or args.games and turns.keys() != args.games:
        ap.error('missing turning points')
    games = {}
    with args.pgn.open(encoding='utf-8') as f:
        for n in range(1, max(turns) + 1):
            game = chess.pgn.read_game(f)
            if game is None:
                ap.error('incomplete PGN')
            if n in turns:
                games[n] = game
    writer = None
    for path in args.engines:
        with path.open('rb') as f:
            digest = hashlib.file_digest(f, 'sha256').hexdigest()
        engine = _Engine(str(path.resolve()), {}, 1, 16)
        try:
            for n, game in games.items():
                for row in trace(engine, game, turns[n]):
                    row.update(engine=engine.name, sha256=digest)
                    if writer is None:
                        writer = csv.DictWriter(sys.stdout, fieldnames=list(row), lineterminator='\n')
                        writer.writeheader()
                    writer.writerow(row)
        finally:
            engine.close()


if __name__ == '__main__':
    main()
