#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise an actual UCI client, including controller-managed pondering."""
import chess, chess.engine
from pathlib import Path
import sys
engine=chess.engine.SimpleEngine.popen_uci(str(Path(sys.argv[1]).resolve()),timeout=15)
try:
    engine.configure({"Threads":2,"Hash":32,"UCI_ShowWDL":True})
    for setup in (None,0,43,501,959):
        board=chess.Board() if setup is None else chess.Board.from_chess960_pos(setup)
        session=object()
        for i in range(10):
            result=engine.play(board,chess.engine.Limit(time=.02),game=session,ponder=True)
            assert result.move in board.legal_moves
            board.push(result.move)
            if board.is_game_over(): break
        info=engine.analyse(board,chess.engine.Limit(depth=5),multipv=3,game=session)
        assert len(info)==3 and len({x['pv'][0] for x in info})==3
        for x in info:
            assert x["pv"][0] in board.legal_moves and 'wdl' in x
        print('OK setup',setup,'plies',board.ply(),'MultiPV',len(info))
    engine.ping()
    print("PASS python-chess client",chess.__version__)
finally:
    engine.quit()
