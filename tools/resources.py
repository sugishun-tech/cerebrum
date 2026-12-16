#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import time,sys,csv
from match import _Engine
out=csv.writer(sys.stdout)
out.writerow(["binary","run","ready_ms","peak_rss_kib"])
for i in range(4):
    for exe in sys.argv[1:][::(-1)**i]:
        start=time.monotonic()
        e=_Engine(exe,{},1,16)
        try:
            ms=(time.monotonic()-start)*1000
            e.send('position startpos')
            e.play("go movetime 400",10)
            with open(f'/proc/{e.proc.pid}/status') as f:
                peak=next(x.split()[1] for x in f if x.startswith('VmHWM'))
            out.writerow([exe,i,round(ms,2),peak])
        finally:
            e.close()
