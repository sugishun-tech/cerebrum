#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Alternating serial measurements with cold TT per position and warm engines."""
import argparse, csv, statistics, time, re, sys
import ctypes
from contextlib import ExitStack
from match import _Engine, openings

def perft(e,depth):
    t=time.monotonic()
    e.send("go perft "+str(depth))
    while True:
        line=e.read(t+120)
        m=re.match(r"Nodes searched\s*:\s*(\d+)",line)
        if m: return int(m[1]), time.monotonic()-t

def process_clock(engine):
    # Ask libc for a clock for the child process, including its worker threads.
    clock = ctypes.c_int()
    err = ctypes.CDLL(None).clock_getcpuclockid(engine.proc.pid, ctypes.byref(clock))
    if err:
        raise OSError(err, "clock_getcpuclockid")
    return clock.value


def measure(engines,args):
    tests=[("perft","",args.perft)] if args.perft else []
    mode,limit=("nodes",args.nodes) if args.nodes else ("search",args.ms)
    tests += [(mode,o,limit) for o in openings("test")[:args.positions]]
    for run in range(args.repeats):
        for i,(kind,pos,limit) in enumerate(tests):
            # Each engine takes each turn once per cycle. Control the effect
            # of a gradually changing machine load without parallel searches.
            order=list(zip("ABC",engines))
            shift=(run+i)%len(order)
            order=order[shift:]+order[:shift]
            for label,e in order:
                e.send("ucinewgame")
                e.ready()
                e.send("position startpos"+(" moves "+pos if pos else ""))
                e.ready()
                if args.cpu:
                    clock = process_clock(e)
                    start = time.clock_gettime_ns(clock)
                if kind!="perft":
                    command = "nodes" if kind=="nodes" else "movetime"
                    move,ms,info=e.play(f"go {command} {limit}",120)
                    n,secs=info['nodes'],ms/1000
                else:
                    n,secs=perft(e,limit)
                    move,info="",{}
                    if limit in (4,5,6) and n!={4:197281,5:4865609,6:119060324}[limit]:
                        raise RuntimeError("perft mismatch")
                cpu = {}
                if args.cpu:
                    cpu_ns = time.clock_gettime_ns(clock) - start
                    cpu = dict(cpu_ms=round(cpu_ns / 1e6, 3), cpu_nps=round(n*1e9/cpu_ns))
                yield dict(engine=label,name=e.name,threads=args.threads,hash_mb=args.hash,
                           run=run,kind=kind,limit=limit,position=pos or 'startpos',move=move,
                           depth=info.get('depth',''),nodes=n,wall_ms=round(secs*1000,3),
                           wall_nps=round(n/secs),reported_nps=info.get('nps',''),**cpu)

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("engine")
    ap.add_argument("baseline")
    ap.add_argument("--third",help="optional third UCI executable (C)")
    ap.add_argument("--arg-a",action="append",default=[])
    ap.add_argument("--arg-b",action="append",default=[])
    ap.add_argument("--threads",type=int,default=1)
    ap.add_argument("--hash",type=int,default=16)
    budget=ap.add_mutually_exclusive_group()
    budget.add_argument("--ms",type=int,default=300)
    budget.add_argument("--nodes",type=int,help="compare a fixed nominal node budget per position")
    ap.add_argument("--cpu", action="store_true", help="add Linux process CPU time and NPS")
    ap.add_argument("--perft",type=int,default=6)
    ap.add_argument("--positions",type=int,default=6)
    ap.add_argument("--repeats",type=int,default=3)
    args=ap.parse_args()
    if (min(args.ms,args.threads,args.hash,args.repeats)<1 or not 1<=args.positions<=20
        or (args.nodes is not None and args.nodes<1) or args.perft<0):
        ap.error('invalid limits')
    with ExitStack() as stack:
        engines=[]
        programs=[(args.engine,args.arg_a),(args.baseline,args.arg_b)]
        if args.third: programs.append((args.third,[]))
        for exe,extra in programs:
            e=_Engine([exe]+extra,{},args.threads,args.hash)
            stack.callback(e.close)
            e.send("position startpos")
            e.play("go movetime 100",30)
            engines.append(e)
        rows=[]
        for row in measure(engines,args):
            if not rows:
                w=csv.DictWriter(sys.stdout,fieldnames=list(row))
                w.writeheader()
            rows.append(row)
            w.writerow(row)
            sys.stdout.flush()
        for kind in sorted(set(r['kind'] for r in rows)):
            for label in 'ABC'[:len(engines)]:
                subset=[r for r in rows if r['kind']==kind and r['engine']==label]
                print(kind,label,len(subset),"median wall nps",
                      statistics.median(r['wall_nps'] for r in subset),file=sys.stderr)
if __name__=='__main__':
    main()
