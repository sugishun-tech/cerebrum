#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure import of the recorded match.py games into Kifu Chess.

Both versions share the same chess module. Check identical notation, result
and final board, then export and reparse the current version outside timing.
"""
import argparse
import csv
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
import re
import sys
import time


def game_class(path):
    spec = spec_from_file_location('kifu_game', path)
    mod = module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod.Game


def state(g):
    return g.board.fen(), g.import_result, list(g.notation()), g.board.move_stack


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('baseline', type=Path, help='previous gui/game.py')
    ap.add_argument('directory', type=Path, nargs='?', default=Path('results/v6'))
    args = ap.parse_args()
    current = game_class(Path(__file__).resolve().parents[1] / 'gui/game.py')
    prior = game_class(args.baseline)
    writer = csv.writer(sys.stdout, lineterminator='\n')
    writer.writerow(('match', 'game', 'plies', 'first', 'current_us', 'previous_us'))
    count = 0
    for path in sorted(args.directory.rglob('*.pgn')):
        text = path.read_text(encoding='utf-8')
        for n, pgn in enumerate(re.split(r'(?m)(?=^\[Event )', text.strip())[1:], 1):
            engines = [current, prior] if count % 2 == 0 else [prior, current]
            data, elapsed = {}, {}
            for cls in engines:
                start = time.perf_counter_ns()
                data[cls] = cls.parse(pgn)
                elapsed[cls] = time.perf_counter_ns() - start
            new = data[current]
            expected = state(new)
            if (expected != state(data[prior]) or new.import_result != pgn.split()[-1] or
                    expected != state(current.parse(new.pgn('White', 'Black')))):
                raise ValueError(f'{path} game {n}: board, notation or result changed')
            writer.writerow((path.stem, n, new.length, 'previous' if count % 2 else 'current',
                             elapsed[current] / 1000, elapsed[prior] / 1000))
            count += 1
    if not count:
        ap.error('no match.py games found')
    print(f'PASS {count} PGN imports, notation and round trips', file=sys.stderr)


if __name__ == '__main__':
    main()
