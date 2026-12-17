#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Short, paired, fixed-node screening of a single change before independent tests."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
import csv
import random
import shlex
import sys

from match import _Engine, _game, openings


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('candidate', help='executable with optional arguments, shell quoting only')
    p.add_argument('baseline')
    p.add_argument('--nodes', type=int, default=2800)
    p.add_argument('--suite', default='v2')
    p.add_argument('--seed', type=int, default=707)
    p.add_argument('--pairs', type=int, default=96)
    p.add_argument('--jobs', type=int, default=2)
    args = p.parse_args()
    lines = openings(args.suite)
    if min(args.nodes, args.pairs, args.jobs) < 1 or args.pairs > len(lines):
        p.error('invalid resources')
    indices = random.Random(args.seed).sample(range(len(lines)), args.pairs)

    def worker(k):
        with ExitStack() as stack:
            players = {}
            for key, cmd in zip('AB', (args.candidate, args.baseline)):
                players[key] = _Engine(shlex.split(cmd), {}, 1, 16)
                stack.callback(players[key].close)
            for i in indices[k::args.jobs]:
                for white in (True, False):
                    row = _game(players, white, lines[i], i, args.nodes, None, 512, 1.)
                    if row['fault']:
                        raise RuntimeError(row)
                    writer.writerow([i, int(white), row['score'], row['plies'], row['termination']])
                    sys.stdout.flush()

    writer = csv.writer(sys.stdout, lineterminator='\n')
    writer.writerow(['index', 'white', 'score', 'plies', 'termination'])
    with ThreadPoolExecutor(args.jobs) as pool:
        list(pool.map(worker, range(args.jobs)))


if __name__ == '__main__':
    main()
