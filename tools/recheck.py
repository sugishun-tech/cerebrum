#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Re-evaluate actual and replayed losing-side moves at equal node budgets.

For each diagnostic point, examine what the winner actually played next.
All values use the player making that move as the point of view. The reply
has the opposite perspective and a different starting position. A reply
is not compared to a counterfactual continuation.
"""
import argparse
import csv
import hashlib
from pathlib import Path
import sys

import chess
import chess.pgn

from match import _Engine
from postmortem import search


def rows(path):
    with path.open(encoding='utf-8') as f:
        for r in csv.DictReader(f):
            if r['pgn'] == args.pgn.name:
                yield r


def analyse(sf, games, turns, replay):
    number = 0
    while (g := chess.pgn.read_game(games)) is not None:
        number += 1
        r = turns.pop(number, None)
        if r is None:
            continue
        moves = list(g.mainline_moves())
        ply = int(r['ply'])
        before = g.board()
        for move in moves[:ply-1]:
            before.push(move)
        if g.errors or before.fen() != r['fen'] or moves[ply-1].uci() != r['played']:
            raise ValueError(f'mismatch, game {number}')
        decision = replay.get(number)
        if decision and (decision['ply'] != r['ply'] or decision['played'] != r['played']):
            raise ValueError(f'replay mismatch, game {number}')
        data = dict(game=number, a=r['a'], ply=ply, fen=r['fen'], budget=args.nodes)
        history = moves[:ply-1]
        tested = {}
        candidates = {'played': r['played'], 'alternative': r['alternative']}
        if decision:
            candidates['replay'] = decision['warm']
        for label, uci in candidates.items():
            if uci not in tested:
                tested[uci] = search(sf, history, args.nodes, force=before.parse_uci(uci))
            data.update(tested[uci].fields(label, before))
        before.push(moves[ply-1])
        reply = search(sf, moves[:ply], args.nodes, force=moves[ply])
        data.update(reply.fields('reply', before))
        yield data
    if turns:
        raise ValueError('unmatched games in turning points file')


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('engine', type=Path)
    ap.add_argument('pgn', type=Path)
    ap.add_argument('turns', type=Path)
    ap.add_argument('--replay', type=Path)
    ap.add_argument('--nodes', type=int, default=200000)
    args = ap.parse_args()
    if args.nodes <= 0:
        ap.error('--nodes must be positive')
    turns = {int(r['game']): r for r in rows(args.turns) if r['status']=='alternative'}
    replay = {int(r['game']): r for r in rows(args.replay)} if args.replay else {}
    if not turns or (args.replay and turns.keys() != replay.keys()):
        ap.error('no matching turns or incomplete replay')
    digest = hashlib.sha256()
    with args.engine.open('rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            digest.update(block)
    engine = _Engine(str(args.engine.resolve()), {}, 1, 16)
    try:
        writer = None
        with args.pgn.open(encoding='utf-8') as games:
            for r in analyse(engine, games, turns, replay):
                r.update(engine=engine.name, sha256=digest.hexdigest())
                if writer is None:
                    writer = csv.DictWriter(sys.stdout, fieldnames=list(r), lineterminator='\n')
                    writer.writeheader()
                writer.writerow(r)
                sys.stdout.flush()
    finally:
        engine.close()
