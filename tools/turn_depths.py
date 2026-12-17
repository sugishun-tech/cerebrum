#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Cold-start the losing side's turns at increasing budgets and validate each move.

The result counts agreements with a diagnostic alternative, not wins or forced
moves. Replay the same game history for each query, without an inherited TT.
"""
import argparse
import csv
import hashlib
from pathlib import Path
import sys

import chess.pgn
from match import _Engine
from postmortem import position


def probe(engine, moves, budget):
    position(engine, moves, True)
    move, _, info = engine.play(f'go nodes {budget}', 60)
    board = chess.Board()
    for m in moves:
        board.push(m)
    candidate = board.parse_uci(move)
    if candidate not in board.legal_moves or not 0 < info['nodes'] <= budget:
        raise ValueError((move, budget, info))
    return move, board.san(candidate), info['depth'], info['nodes']


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('engine', type=Path)
    ap.add_argument('pgn', type=Path)
    ap.add_argument('turns', type=Path)
    args = ap.parse_args()
    with args.turns.open() as f:
        cases = {int(r['game']): r for r in csv.DictReader(f)
                 if r['pgn'] == args.pgn.name and r['status'] == 'alternative'}
    if not cases:
        ap.error('no diagnostic points')
    with args.engine.open('rb') as f:
        digest = hashlib.file_digest(f, 'sha256').hexdigest()
    out = csv.writer(sys.stdout, lineterminator='\n')
    out.writerow('game,a,ply,budget,played,alternative,chosen,san,depth,nodes,engine,sha256'.split(','))
    engine = _Engine(str(args.engine.resolve()), {}, 1, 16)
    try:
        with args.pgn.open() as f:
            i = 0
            while (g := chess.pgn.read_game(f)) is not None:
                i += 1
                if i not in cases:
                    continue
                r = cases.pop(i)
                ply, n = int(r['ply']), int(g.headers['NodesPerMove'])
                moves = list(g.mainline_moves())
                b = g.board()
                for m in moves[:ply-1]:
                    b.push(m)
                if g.errors or b.fen() != r['fen'] or moves[ply-1].uci() != r['played']:
                    raise ValueError(f'mismatched turn in game {i}')
                for budget in (n, 5*n, 20*n):
                    result = probe(engine, moves[:ply-1], budget)
                    out.writerow([i, r['a'], ply, budget, r['played'], r['alternative'],
                                  *result, engine.name, digest])
                sys.stdout.flush()
        if cases:
            raise ValueError(f'unknown games: {list(cases)}')
    finally:
        engine.close()


if __name__ == '__main__':
    main()
