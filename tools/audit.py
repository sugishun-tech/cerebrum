#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate archived game records against summaries."""
import chess.pgn,csv,json
from pathlib import Path
for p in sorted(Path("results").rglob("*.pgn")):
    count=0
    with p.open() as f:
        while g:=chess.pgn.read_game(f):
            assert not g.errors and g.headers["Result"] in ("1-0","0-1","1/2-1/2"),p
            count+=1
    if p.with_suffix(".json").exists():
        obj=json.loads(p.with_suffix(".json").read_text())
        with p.with_suffix(".csv").open() as f: rows=list(csv.DictReader(f))
        assert obj["finished"] and len(rows)==count==obj["settings"]["games"]
        assert abs(sum(float(r["score"]) for r in rows)/count-obj["score"])<1e-8
    print("OK",p,count)
