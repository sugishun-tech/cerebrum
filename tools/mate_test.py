#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure mate-in-one choices at tiny node budgets on match.py games.

    PYTHONPATH=gui python3 tools/mate_test.py results/v7/base.pgn ./cerebrum-native > mates.csv

Feed the last nonterminal FEN of each checkmated game, after ucinewgame.
Every legal mating move scores, including alternatives to the recorded move.
Game numbers are 1-based and count draws. Repeated positions stay in the set.
"""
import argparse
from collections import Counter
import csv
import hashlib
from pathlib import Path
import sys

import chess
import chess.pgn

from match import _Engine


def examples(path):
    with path.open(encoding='utf-8') as source:
        n = 0
        while (g := chess.pgn.read_game(source)) is not None:
            n += 1
            h = g.headers
            if g.errors or h['Result'] == '*':
                raise ValueError(f'Invalid or incomplete game {n}')
            if h.get('EndReason') != 'checkmate':
                continue
            b = g.end().board()
            if not b.is_checkmate() or b.result() != h['Result']:
                raise ValueError(f'Inconsistent mate result in game {n}')
            actual = b.pop()
            winner = h['White' if b.turn else 'Black'].split()[0]
            yield n, winner, b.copy(stack=False), actual


def measure(path, engine_path, cases, writer):
    with engine_path.open('rb') as f:
        digest = hashlib.file_digest(f, 'sha256').hexdigest()
    engine = _Engine(str(engine_path.resolve()), {}, 1, 16)
    try:
        for budget in (1, 8, 32, 128):
            hits, totals = Counter(), Counter()
            for n, winner, board, actual in cases:
                fen = board.fen()
                engine.send('ucinewgame')
                engine.ready()
                engine.send('position fen ' + fen)
                move, _, info = engine.play(f'go nodes {budget}', 30)
                chosen = board.parse_uci(move)
                if chosen not in board.legal_moves:
                    raise ValueError(f'Illegal move {move} in game {n}')
                board.push(chosen)
                mate = board.is_checkmate()
                board.pop()
                hits[winner] += int(mate)
                totals[winner] += 1
                writer.writerow((path.name, n, winner, fen, actual.uci(), budget, move,
                                 int(mate), info.get('nodes', ''), engine.name, digest))
            groups = ' '.join(f'{k}: {hits[k]}/{totals[k]}' for k in sorted(totals))
            print(f'{engine.name}, nodes={budget}: {sum(hits.values())}/{len(cases)}  {groups}',
                  file=sys.stderr)
    finally:
        engine.close()


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('pgn', type=Path)
    ap.add_argument('engine', type=Path, nargs='+')
    args = ap.parse_args()
    positions = list(examples(args.pgn))
    if not positions:
        ap.error('no match.py checkmates found')
    out = csv.writer(sys.stdout, lineterminator='\n')
    out.writerow('pgn game winner fen actual budget chosen mate nodes engine sha256'.split())
    for exe in args.engine:
        measure(args.pgn, exe, positions, out)
