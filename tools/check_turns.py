#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Audit v5 through v8 diagnostic tables against the PGNs, without running any engines.

This checks provenance, joins, move legality and calculated fields. It cannot
verify that a reported engine evaluation is correct or that a move caused a loss.
"""
import argparse
from collections import Counter
import csv
import json
import math
from pathlib import Path
import re

import chess
import chess.pgn


def require(condition, problem):
    if not condition:
        raise ValueError(problem)


def table(path, expected):
    with path.open(encoding='utf-8', newline='') as fh:
        rows = {}
        for r in csv.DictReader(fh):
            n = int(r['game'])
            require(n not in rows and None not in r and None not in r.values(),
                    f'{path} #{n}: duplicate or malformed row')
            rows[n] = r
    require(set(rows) == set(expected), f'{path}: missing or extra {sorted(rows.keys() ^ set(expected))}')
    return rows


def pgn(path, subset=None):
    games = {}
    with path.open(encoding='utf-8') as fh:
        number = 0
        while (g := chess.pgn.read_game(fh)) is not None:
            number += 1
            require(not g.errors and g.headers['Result'] in ('1-0', '0-1', '1/2-1/2'),
                    f'{path} #{number}: invalid PGN')
            if g.headers['Result'] != '1/2-1/2' and (subset is None or number in subset):
                games[number] = g
            if subset is not None and number >= max(subset):
                break
    if subset is not None:
        require(games.keys() == subset, f'{path}: expected decisive games {subset}')
    return games


def line(board, r, prefix, where):
    san = r[prefix + '_pv']
    b = board.copy(stack=False)
    moves = [b.push_san(t) for t in san.split() if not re.fullmatch(r'\d+\.(?:\.\.)?', t)]
    require(1 <= len(moves) <= 10 and moves[0].uci() == r[prefix]
            and board.variation_san(moves) == san, f'{where}: {prefix} PV')
    require(int(r[prefix + '_nodes']) > 0 and int(r[prefix + '_depth']) > 0,
            f'{where}: {prefix} budget')
    score = r[prefix + '_score']
    if score.startswith('M'):
        require(re.fullmatch(r'M[+-][1-9]\d*', score), f'{where}: mate score')
        return math.copysign(1., int(score[1:]))
    return math.tanh(int(score) / 130)


def check_turns(path, games, source, analyst, budget=90000):
    rows = table(path, games)
    points = {}
    counts = Counter()
    for n, g in games.items():
        r, h = rows[n], g.headers
        where = f'{path} #{n}'
        color = 'white' if h['Result'] == '0-1' else 'black'
        loser = h[color.title()].split()[0]
        require((r['pgn'], r['round'], r['result'], r['reason']) ==
                (source, h['Round'], h['Result'], h['EndReason']), where + ': PGN identity')
        require((r['color'], r['loser'], r['a']) ==
                (color, loser, 'loss' if loser == 'A' else 'win'), where + ': losing side')
        require((r['engine'], r['sha256']) == analyst and
                (int(r['scan']), int(r['verify']), int(r['candidates'])) == (6000, budget, 4),
                where + ': analyst or limits')
        status = r['status']
        counts[status] += 1
        if status != 'alternative':
            require(status in ('forfeit', 'no_gain', 'no_choice') and
                    (status == 'forfeit') == (r['reason'] in ('time forfeit', 'watchdog',
                                                             'engine failure', 'illegal move')),
                    where + ': non-board result')
            require(not any(v for k, v in r.items() if k in ('fen', 'ply', 'gain', 'game_line')
                            or k.startswith(('played', 'alternative', 'free'))), where + ': stray data')
            continue
        moves = list(g.mainline_moves())
        i = int(r['ply']) - 1
        start = 0 if h['OpeningMoves'] == 'startpos' else len(h['OpeningMoves'].split())
        require(start <= i < len(moves) - 1 and h['EndReason'] == 'checkmate', where + ': ply')
        b = g.board()
        for move in moves[:i]:
            b.push(move)
        require(b.fen() == r['fen'] and b.turn == (color == 'white') and
                b.variation_san(moves[i:i+10]) == r['game_line'] and moves[i].uci() == r['played'],
                where + ': FEN or game continuation')
        require(r['played'] != r['alternative'] == r['free'], where + ': choices')
        values = {k: line(b, r, k, where) for k in ('played', 'alternative', 'free')}
        gain = values['alternative'] - values['played']
        require(gain > 0 and round(gain, 6) == float(r['gain']), where + ': gain')
        points[n] = (r, b, moves[i+1], start, h.get('NodesPerMove'))
    print(f'PASS {path.name}: {len(rows)} decisive games, {dict(sorted(counts.items()))}')
    return points


def check_replay(path, points, engine, settings='', original=False):
    rows = table(path, points)
    repeated = 0
    for n, (turn, board, _, start, nodes) in points.items():
        r = rows[n]
        where = f'{path} #{n}'
        require(all(r[k] == turn[k] for k in ('pgn', 'round', 'a', 'color', 'ply',
                                               'played', 'alternative')), where + ': turn identity')
        require((r['engine'], r['sha256']) == engine and r['settings'] == settings,
                where + ': engine or settings')
        prior = (int(r['ply']) - 1 - start) // 2
        require(r['nodes'] == nodes and int(r['prior']) == prior and
                0 <= int(r['changed']) <= prior, where + ': replay history')
        for key in ('warm', 'cold'):
            require(chess.Move.from_uci(r[key]) in board.legal_moves and int(r[key + '_depth']) > 0,
                    where + ': ' + key)
        if original and r['a'] == 'loss':
            require(r['changed'] == '0' and r['warm'] == r['played'], where + ': original replay')
            repeated += 1
    extra = f', {repeated} original losses reproduced' if original else ''
    print(f'PASS {path.name}: {len(rows)} replay pair(s){extra}')
    return rows


def check_scores(path, points, replay=None):
    rows = table(path, points)
    identical = 0
    for n, (turn, board, reply, _, _) in points.items():
        r, where = rows[n], f'{path} #{n}'
        require(all(r[k] == turn[k] for k in ('a', 'ply', 'fen', 'played', 'alternative',
                                               'engine', 'sha256')) and int(r['budget']) == 200000,
                where + ': recheck identity')
        for key in ('played', 'alternative'):
            line(board, r, key, where)
        if replay is not None:
            require(r['replay'] == replay[n]['warm'], where + ': warm move')
            line(board, r, 'replay', where)
            for key in ('played', 'alternative'):
                if r[key] == r['replay']:
                    require(all(r[key + s] == r['replay' + s] for s in
                                ('_score', '_depth', '_nodes', '_pv')), where + ': duplicate search')
                    identical += 1
        b = board.copy(stack=False)
        b.push_uci(r['played'])
        require(reply.uci() == r['reply'], where + ': actual reply')
        line(b, r, 'reply', where)
    extra = f', {identical} identical moves with identical evaluations' if replay is not None else ''
    print(f'PASS {path.name}: {len(rows)} actual replies{extra}')


def verify_v7(root):
    def executable(stem, side):
        data = json.loads((root / (stem + '.json')).read_text())
        return data['engines'][side]['name'], data['sha256_' + side.lower()]

    old = executable('base', 'A')
    new, sf = executable('fish', 'A'), executable('fish', 'B')
    turns = {}
    total = 0
    for stem in ('base', 'baseclock', 'fish', 'clock', 'deep', 'long',
                 'duel', 'time'):
        require(executable(stem, 'A') == (old if stem.startswith('base') else new) and
                executable(stem, 'B') == (old if stem in ('duel', 'time') else sf),
                f'Binary mismatch in {stem}')
        source = root / (stem + '.pgn')
        games = pgn(source)
        total += len(games)
        turns[stem] = check_turns(root / (stem + '-turns.csv'), games, source.name, sf)
    print(f'Total: {total} decisive games, {sum(map(len, turns.values()))} alternatives')
    base = turns['base']
    prior = check_replay(root / 'base-replay.csv', base, old, original=True)
    replay = check_replay(root / 'new-replay.csv', base, new)
    check_scores(root / 'recheck.csv', base, replay)
    for stem in ('fish', 'deep'):
        check_scores(root / (stem + '-recheck.csv'), turns[stem])
        check_replay(root / (stem + '-replay.csv'), turns[stem], new, original=True)
    check_traces(root, old, new, base, prior, replay, (5, 6, 19, 32, 35, 58, 123), 8000)
    check_depths(root / 'depths.csv', turns['fish'], new)
    check_mates(root / 'mates.csv', root / 'base.pgn', old, new)
    check_mates(root / 'holdout-mates.csv', root.parent / 'v6/fresh.pgn', old, new)


def check_depths(path, turns, engine):
    remaining = {(i, k * int(t[-1])) for i, t in turns.items() for k in (1, 5, 20)}
    totals, hits = Counter(), Counter()
    with path.open(encoding='utf-8', newline='') as f:
        for r in csv.DictReader(f):
            n, budget = int(r['game']), int(r['budget'])
            t, board, *_ = turns[n]
            require((n, budget) in remaining and (r['engine'], r['sha256']) == engine
                    and all(t[k] == r[k] for k in ('a', 'ply', 'played', 'alternative'))
                    and 0 < int(r['nodes']) <= budget and int(r['depth']) > 0
                    and board.san(board.parse_uci(r['chosen'])) == r['san'],
                    f'{path} #{n}: inconsistent record')
            remaining.remove((n, budget))
            totals[r['a']] += 1
            hits[r['a'], budget] += int(r['chosen'] == r['alternative'])
    require(not remaining, f'{path}: missing entries')
    print(f'PASS {path.name}: {dict(totals)} probes, agreements {dict(sorted(hits.items()))}')


def check_mates(path, source, old, new):
    final = {}
    for i, g in pgn(source).items():
        if g.headers['EndReason'] != 'checkmate':
            continue
        board = g.end().board()
        require(board.is_checkmate(), f'{source} #{i}: expected mate')
        actual = board.pop().uci()
        winner = g.headers['White' if board.turn else 'Black'].split()[0]
        final[i] = (board.fen(), actual, winner)
    todo = {(s, i, n) for s in (old, new) for i in final for n in (1, 8, 32, 128)}
    hits = Counter()
    with path.open(encoding='utf-8', newline='') as f:
        for r in csv.DictReader(f):
            identity = (r['engine'], r['sha256'])
            number, budget = int(r['game']), int(r['budget'])
            key = identity, number, budget
            require(key in todo and r['pgn'] == source.name and
                    (r['fen'], r['actual'], r['winner']) == final[number],
                    f'{path} {key}: inconsistent mate record')
            todo.remove(key)
            board = chess.Board(r['fen'])
            board.push_uci(r['chosen'])
            hit = int(board.is_checkmate())
            require(hit == int(r['mate']) and 0 < int(r['nodes']) <= budget,
                    f'{path} {key}: invalid choice or budget')
            hits[identity[0], budget] += hit
    require(not todo, f'{path}: {len(todo)} missing entries')
    print(f'PASS {path.name}: {len(final)} positions, {dict(sorted(hits.items()))}')


def verify_v6(root):
    def executable(stem, side):
        data = json.loads((root / (stem + '.json')).read_text())
        return data['engines'][side]['name'], data['sha256_' + side.lower()]

    old = executable('dev/base', 'A')
    new, sf = executable('sf', 'A'), executable('sf', 'B')
    turns = {}
    total = 0
    for stem in ('dev/base', 'dev/baseclock', 'sf', 'clock', 'fresh', 'long',
                 'direct', 'directnodes'):
        require(executable(stem, 'A') == (old if stem.startswith('dev/') else new) and
                executable(stem, 'B') == (old if stem.startswith('direct') else sf),
                f'Binary mismatch in {stem}')
        source = root / (stem + '.pgn')
        games = pgn(source)
        total += len(games)
        turns[stem] = check_turns(root / (stem + '-turns.csv'), games, source.name, sf)
    print(f'Total: {total} decisive games, {sum(map(len, turns.values()))} alternatives')
    base = turns['dev/base']
    prior = check_replay(root / 'dev/base-replay.csv', base, old, original=True)
    replay = check_replay(root / 'new-replay.csv', base, new)
    check_scores(root / 'recheck.csv', base, replay)
    for stem in ('sf', 'fresh'):
        check_scores(root / (stem + '-recheck.csv'), turns[stem])
        check_replay(root / (stem + '-replay.csv'), turns[stem], new, original=True)
    check_traces(root, old, new, base, prior, replay, (4, 6, 27, 29, 33, 64, 68, 72, 96), 6500)


def check_traces(root, old, new, base, prior, replay, numbers, budget):
    traces = {}
    with (root / 'iterations.csv').open(encoding='utf-8', newline='') as f:
        for r in csv.DictReader(f):
            n = int(r['game'])
            signature = (r['engine'], r['sha256'])
            require(signature in (old, new), 'unknown engine in trace')
            origin = (prior if signature == old else replay)[n]
            where = f'iterations.csv #{n}: {signature[0]}'
            require(r['ply'] == origin['ply'] and r['limit'] == origin['nodes']
                    and r['bestmove'] == origin['warm'], where + ' replay mismatch')
            require(r['unit'] in ('mate', 'cp') and r['bound'] in
                    ('exact', 'upperbound', 'lowerbound') and int(r['depth']) > 0
                    and re.fullmatch(r'[+-]?\d+', r['score']), where + ' invalid score')
            k = n, signature
            require(traces.get(k, 0) <= int(r['nodes']) <= int(r['limit']),
                    where + ' non-monotone node count')
            traces[k] = int(r['nodes'])
            b = base[n][1].copy(stack=False)
            moves = [b.push_san(t) for t in r['pv'].split() if not re.fullmatch(r'\d+\.(?:\.\.)?', t)]
            require(moves and base[n][1].variation_san(moves) == r['pv'], where + ' PV')
    expect = {(n, sig) for n in numbers for sig in (old, new)}
    require(traces.keys() == expect and all(v == budget for v in traces.values()),
            'incomplete iteration traces')
    print(f'PASS iterations.csv: {len(traces)} complete traces')


def verify_v8(root):
    def executable(stem, side):
        data = json.loads((root / (stem + '.json')).read_text())
        return data['engines'][side]['name'], data['sha256_' + side.lower()]

    old, new, sf = executable('base', 'A'), executable('fish', 'A'), executable('fish', 'B')
    turns, total = {}, 0
    for stem in ('base', 'fish', 'deep', 'baseclock', 'clock', 'oldcheck', 'newcheck', 'oldfinal', 'newfinal', 'duel'):
        a = old if stem in ('base', 'baseclock', 'oldcheck', 'oldfinal') else new
        b = old if stem == 'duel' else sf
        require(executable(stem, 'A') == a and executable(stem, 'B') == b,
                f'Binary mismatch in {stem}')
        source = root / (stem + '.pgn')
        games = pgn(source)
        total += len(games)
        turns[stem] = check_turns(root / (stem + '-turns.csv'), games, source.name, sf)
    print(f'Total: {total} decisive games, {sum(map(len, turns.values()))} alternatives')
    replay = check_replay(root / 'fish-replay.csv', turns['fish'], new, original=True)
    check_depths(root / 'depths.csv', turns['fish'], new)
    for stem in ('base', 'fish'):
        check_scores(root / (stem + '-recheck.csv'), turns[stem])

    # Compare move sequences, not raw PGN bytes, which include engine names.
    def lines(stem):
        with (root / (stem + '.pgn')).open(encoding='utf-8') as f:
            while (g := chess.pgn.read_game(f)) is not None:
                yield (g.headers['OpeningMoves'], g.headers['White'].startswith('A '),
                       g.headers['Result'], list(g.mainline_moves()))
    before, after = list(lines('base')), list(lines('fish'))
    require(len(before) == len(after) == 128, 'fixed-node sample')
    print('Identical games at 7000 nodes:', sum(a == b for a, b in zip(before, after)))
    seen = set()
    for a, b in [('baseclock', 'clock'), ('oldcheck', 'newcheck'), ('oldfinal', 'newfinal')]:
        starts = [r[:2] for r in lines(a)]
        require(starts == [r[:2] for r in lines(b)], 'unpaired clock samples')
        pool = {r[0] for r in starts}
        require(not (pool & seen), 'reused clock openings')
        seen.update(pool)
    require(len(seen) == 256, 'incomplete time control set')
    print(f'PASS {len(seen)} unique clock openings matched by side and order')
    # All move sequences matched at the same budget. Replay data from the
    # new build also gives the expected best moves for old-build traces.
    require(before == after, 'identical fixed-node games required for shared replay')
    check_traces(root, old, old, turns['base'], replay, replay, turns['base'], 7000)


def verify(root):
    if root.name == 'v8':
        return verify_v8(root)
    if root.name == 'v7':
        return verify_v7(root)
    if root.name == 'v6':
        return verify_v6(root)
    # The two baseline matches and earlier loss cases are shared by both builds.
    pilot = root.parent / 'v5' if root.name == 'release' else root
    final = root != pilot

    def executable(stem, side):
        folder = pilot if stem.startswith('base-') else root
        data = json.loads((folder / (stem + '.json')).read_text())
        return data['engines'][side]['name'], data['sha256_' + side.lower()]

    old, new, sf = executable('base-sf', 'A'), executable('sf', 'A'), executable('sf', 'B')
    require(sf == executable('base-sf', 'B'), 'Stockfish identity differs between matches')
    turns = {}
    total = 0
    for name in ('base-sf', 'base-clock', 'sf', 'clock', 'direct', 'long'):
        folder = pilot if name.startswith('base-') else root
        require(executable(name, 'A') == (old if name.startswith('base-') else new) and
                executable(name, 'B') == (old if name == 'direct' else sf),
                f'Binary mismatch in {name}')
        games = pgn(folder / (name + '.pgn'))
        total += len(games)
        stem = 'base' if name == 'base-sf' else name
        turns[name] = check_turns(folder / (stem + '-turns.csv'), games, name + '.pgn', sf)
    print(f'Total: {total} decisive games, {sum(map(len, turns.values()))} alternatives')
    base = turns['base-sf']
    check_replay(pilot / 'base-replay.csv', base, old, original=True)
    check_replay(root / 'sf-replay.csv', turns['sf'], new, original=True)
    replay = check_replay(root / 'new-replay.csv', base, new)
    check_replay(pilot / 'no-qselect.csv', {12: base[12]}, old, 'QSelective=0')
    check_scores(root / 'recheck.csv', base, replay)
    check_scores(root / 'sf-recheck.csv', turns['sf'])
    source = root.parent / 'v4' / 'fixed-sf.pgn'
    legacy = check_turns(pilot / 'legacy-turn.csv', pgn(source, {8}), source.name, sf, 600000)
    check_replay(root / 'legacy-replay.csv', legacy, new)
    if final:
        cases = check_turns(pilot / 'sf-turns.csv', pgn(pilot / 'sf.pgn'), 'sf.pgn', sf)
        contact = check_replay(root / 'contact.csv', {119: cases[119]}, new)
        require(contact[119]['warm'] == contact[119]['cold'] == cases[119][0]['alternative'],
                'Smothered mate defense missed')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path, nargs='?', default=Path('results/release'))
    verify(parser.parse_args().directory)
