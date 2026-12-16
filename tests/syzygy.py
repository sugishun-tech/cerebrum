#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Optional KQvK probe test with user-supplied Syzygy files."""
from pathlib import Path
import re, sys
from check import UCI, require
import chess, chess.syzygy
path=Path(sys.argv[2]).resolve()
fen="8/8/8/8/8/4K3/Q7/6k1 w - - 0 1"
b=chess.Board(fen)
with chess.syzygy.open_tablebase(str(path)) as db, UCI(sys.argv[1],30) as e:
    e.init()
    e.send(f"setoption name SyzygyPath value {path}")
    e.ready()
    e.send("position fen "+fen)
    e.send("d")
    report="\n".join(e.ready())
    for key,expected in [('WDL',db.probe_wdl(b)),('DTZ',db.probe_dtz(b))]:
        m=re.search("Tablebases "+key+r":\s+(-?\d+) \(1\)",report)
        require(m and int(m[1])==expected,report)
        print(key,expected)
    best,lines=e.search("fen "+fen,"depth 6")
    require(any(re.search(r"tbhits [1-9]",s) for s in lines),str(lines))
    b.push_uci(best)
    require(db.probe_wdl(b)==-2,"Lost winning result")
    print("PASS KQvK",best)
