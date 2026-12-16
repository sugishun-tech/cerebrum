#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Time to a unique shortest KQvK mate move. External Syzygy is disabled. Internal solvers still apply."""
import argparse,csv,random,sys,time
from contextlib import ExitStack
from pathlib import Path
import chess,chess.syzygy
from match import _Engine

def generate(base):
    # In winning KQvK with no pawn, a zeroing move by the defender would
    # draw immediately. DTZ thus gives the distance to checkmate.
    rng=random.Random(9143)
    for plies in (5,7,9,11,13,15):
        found=set()
        for _ in range(50000):
            b=chess.Board(None)
            for square,p in zip(rng.sample(range(64),3),'KQk'):
                b.set_piece_at(square,chess.Piece.from_symbol(p))
            if not b.is_valid() or b.fen() in found or base.probe_dtz(b)!=plies: continue
            best=[]
            for m in list(b.legal_moves):
                b.push(m)
                if base.probe_dtz(b)==1-plies: best.append(m.uci())
                b.pop()
            if len(best)==1:
                found.add(b.fen())
                yield b.fen(),best[0],plies
                if len(found)==6: break
        if len(found)!=6: raise RuntimeError("insufficient boards")

def solve(e,fen,best,ms):
    e.send("ucinewgame")
    e.ready()
    e.send("position fen "+fen)
    e.ready()
    t=time.monotonic()
    e.send(f"go movetime {ms}")
    stable=None
    while True:
        fields=e.read(t+10).split()
        if not fields: continue
        if fields[0]=='bestmove':
            ok=int(fields[1]==best)
            if ok and stable is None: stable=time.monotonic()
            return fields[1],ok,round((stable-t)*1000,3) if ok else ''
        if fields[0]=='info' and 'pv' in fields:
            i=fields.index('pv')+1
            if i<len(fields):
                if fields[i]!=best: stable=None
                elif stable is None: stable=time.monotonic()

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("engine")
    ap.add_argument("baseline")
    ap.add_argument("--generate",help="directory of KQvK.rtbw/.rtbz; emit fixtures and exit")
    ap.add_argument("--ms",type=int,default=100)
    a=ap.parse_args()
    if a.generate:
        with chess.syzygy.open_tablebase(a.generate) as tb:
            csv.writer(sys.stdout).writerows(generate(tb))
        return
    if a.ms<1: ap.error("positive --ms required")
    tests=Path(__file__).with_name("kqvk.csv")
    out=csv.writer(sys.stdout)
    out.writerow(['engine','fen','expected','mate_plies','limit_ms','move','solved','stable_ms'])
    with ExitStack() as stack:
        engines=[]
        for exe in (a.engine,a.baseline):
            e=_Engine(exe,{"SyzygyProbeLimit":0},1,16)
            stack.callback(e.close)
            engines.append(e)
        for i,(fen,m,plies) in enumerate(csv.reader(tests.read_text().splitlines())):
            for j in (i%2,1-i%2):
                out.writerow(['AB'[j],fen,m,plies,a.ms,*solve(engines[j],fen,m,a.ms)])
if __name__=='__main__':
    main()
