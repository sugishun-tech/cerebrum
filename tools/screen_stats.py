#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""One-sided randomization test of paired game scores for a preselected candidate."""
import argparse
import csv
from collections import Counter, defaultdict
from pathlib import Path


def summarize(path):
    with path.open(encoding="utf-8") as f:
        rows = list(csv.DictReader(f))
    pairs = defaultdict(dict)
    scores = Counter()
    for r in rows:
        i, color, score = int(r['index']), int(r['white']), float(r['score'])
        if color not in (0, 1) or color in pairs[i] or score not in (0., .5, 1.):
            raise ValueError(r)
        pairs[i][color] = score
        scores[score] += 1
    if not rows or len(rows) != 2*len(pairs):
        raise ValueError(f"{path}: missing games")
    # Null hypothesis: for each independent opening, swapping the engine
    # labels does not change the distribution. Unit = one half point.
    diffs = [int(2*(p[0]+p[1]-1)) for p in pairs.values()]
    ways = Counter({0: 1})
    for d in diffs:
        nxt = Counter()
        for total, count in ways.items():
            nxt[total+d] += count
            nxt[total-d] += count
        ways = nxt
    p = sum(n for t,n in ways.items() if t >= sum(diffs)) / (2**len(diffs))
    return (scores[1.],scores[.5],scores[0.],(scores[1.]+scores[.5]/2)/len(rows),p)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('files',nargs='+',type=Path)
    for filename in parser.parse_args().files:
        w,d,l,rate,p = summarize(filename)
        print(f'{filename.stem} {w} {d} {l} {rate:.3%} p={p:.6f}')
