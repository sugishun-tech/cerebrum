#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check paired game records independently of the match driver."""
import argparse
from collections import Counter
import csv
import json
from pathlib import Path
import chess
import chess.pgn


def verify(prefix):
    with prefix.with_suffix('.json').open() as f:
        summary = json.load(f)
    with prefix.with_suffix('.csv').open() as f:
        games = list(csv.DictReader(f))
    if not summary['finished'] or len(games) != summary['settings']['games'] or len(games) % 2:
        raise ValueError(f'{prefix}: incomplete match')
    scores = []
    pairs = [0] * 5
    openings = set()
    ends = Counter()
    with prefix.with_suffix('.pgn').open() as f:
        for i, row in enumerate(games):
            def require(cond, problem):
                if not cond:
                    raise ValueError(f'{prefix}, game {i+1}: {problem}')
            g = chess.pgn.read_game(f)
            require(g and not g.errors, 'PGN parse failure')
            h = g.headers
            a_white = row['a_white'] == 'True'
            require(h['White'].startswith('A ' if a_white else 'B '), 'white assignment')
            require(h['Black'].startswith('B ' if a_white else 'A '), 'black assignment')
            require(h['Round'] == row['seed'] and h['OpeningMoves'] == row['opening'], 'opening metadata')
            if i % 2:
                last = games[i-1]
                require(row['opening'] == last['opening'] and row['seed'] == last['seed']
                        and row['a_white'] != last['a_white'], 'pairing')
            else:
                openings.add(row['opening'])
            board = g.board()
            moves = []
            for move in g.mainline_moves():
                require(move in board.legal_moves, 'illegal move')
                moves.append(move.uci())
                board.push(move)
            opening = row['opening'].split()
            require(moves[:len(opening)] == opening and len(moves) == int(row['plies']), 'move sequence')
            result = h['Result']
            reason = row['termination']
            ends[reason] += 1
            require(h['EndReason'] == reason and result == row['result'], 'PGN versus CSV')
            if row['fault']:
                require(reason in {'time forfeit', 'watchdog', 'engine failure', 'illegal move'}, 'fault type')
                require((result == '1-0') == (a_white != (row['fault'] == 'A')), 'forfeit score')
            elif reason == 'ply cap':
                require(len(moves) - len(opening) == summary['settings']['max_plies'] and
                        result == '1/2-1/2', 'ply cap')
            elif reason in {'threefold_repetition', 'fifty_moves'}:
                require(result == '1/2-1/2' and (board.is_repetition(3) if reason == 'threefold_repetition'
                        else board.is_fifty_moves()), 'draw claim')
            else:
                outcome = board.outcome()
                require(outcome and result == outcome.result() and
                        reason == outcome.termination.name.lower(), 'terminal position')
            score = 0.5 if result == '1/2-1/2' else float((result == '1-0') == a_white)
            require(score == float(row['score']), 'score')
            scores.append(score)
            if i % 2:
                pairs[int(2 * sum(scores[-2:]))] += 1
        if chess.pgn.read_game(f) is not None:
            raise ValueError(f'{prefix}: extra PGN')
    if (summary['pentanomial'] != pairs or abs(summary['score'] - sum(scores)/len(scores)) > 1e-9
        or summary['terminations'] != ends or len(openings) != summary['distinct_openings']
        or (summary['settings']['pairs_unique'] and len(openings) * 2 != len(scores))
        or [scores.count(x) for x in (1,.5,0)] != [summary[k] for k in ('wins','draws','losses')]):
        raise ValueError(f'{prefix}: inconsistent summary')
    print(f"PASS {prefix.name}: {len(scores)} games, {len(openings)} openings, "
          f"+{scores.count(1)} ={scores.count(.5)} -{scores.count(0)}, "
          f"score {sum(scores)/len(scores):.3%}, faults {sum(bool(r['fault']) for r in games)}")
    return len(scores)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path, nargs='?', default=Path('results/v4'))
    args = parser.parse_args()
    files = sorted(args.directory.glob('*.pgn'))
    if not files:
        parser.error('No PGNs')
    print('Total verified games', sum(verify(f) for f in files))
