#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run real QTest input against two local engines with an isolated settings directory."""

import os
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import time

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
tmp = TemporaryDirectory()
os.environ["XDG_CONFIG_HOME"] = tmp.name
from PyQt5.QtCore import Qt, QPoint, QTimer
from PyQt5.QtTest import QTest
from PyQt5.QtWidgets import QApplication, QPushButton
import chess
from kifu import application, Game, Settings, Window, executable

if len(sys.argv) != 3:
    raise SystemExit("test_gui.py /path/to/cerebrum /path/to/stockfish")
paths = {k: str(Path(s).absolute()) for k, s in zip(("Cerebrum", "Stockfish"), sys.argv[1:])}
assert all(map(executable, paths.values()))
app = application()
app.setQuitOnLastWindowClosed(False)
w = Window()
w.paths = paths
w.show()
w.activateWindow()
QTest.qWait(60)
v = w.view


def wait(fn, seconds=8):
    limit = time.monotonic() + seconds
    while not fn():
        QTest.qWait(12)
        assert time.monotonic() < limit, (w.status.text(), w.detail.text(), w.game.board.fen())


def click(sq):
    center = v.point(chess.parse_square(sq)) + QPoint(v.unit // 2, v.unit // 2)
    QTest.mouseClick(v, Qt.LeftButton, pos=center)


def role(side, slot):
    c = w.players[side].role
    c.setCurrentIndex(c.findData(slot))


def key(code):
    w.activateWindow()
    QTest.qWait(15)
    QTest.keyClick(w, code)
    QTest.qWait(8)


def pick_promotion():
    dialog = app.activeModalWidget()
    dialog.findChildren(QPushButton)[-1].click()


try:
    role(True, "")
    role(False, "")
    w.new.click()
    click("e2")
    click("e4")
    assert w.game.board.peek().uci() == "e2e4"
    # Standard FEN keeps a double push even if no enemy pawn can take it.
    assert w.text_for(False).split()[3] == "e3"
    after_e4 = Game.parse(w.text_for(False))
    assert Game.parse(after_e4.pgn("A", "B")).board.ep_square == chess.E3
    key(Qt.Key_F)
    assert not v.white_bottom and w.players[True].y() < w.players[False].y()
    click("c7")
    click("c5")
    assert w.game.board.peek().uci() == "c7c5"
    key(Qt.Key_Left)
    assert w.game.index == 1
    key(Qt.Key_Right)
    assert w.game.index == 2
    w.undo.click()
    click("e7")
    click("e5")
    assert not w.redo.isEnabled() and w.game.board.peek().uci() == "e7e5"
    assert w.table.item(0, 2).text() == "e5"
    cell = w.table.visualItemRect(w.table.item(0, 1))
    QTest.mouseClick(w.table.viewport(), Qt.LeftButton, pos=cell.center())
    assert w.game.index == 1
    w.redo.click()
    assert Game.parse(w.text_for(True)).board.fen() == w.game.board.fen()
    print("PASS manual moves, rotation, history, branching and PGN")
    w.parse("8/4P3/8/8/8/2k5/8/1K6 w - - 0 1")
    click("e7")
    QTimer.singleShot(20, pick_promotion)
    click("e8")
    assert w.game.board.peek().promotion == chess.KNIGHT and w.finished
    w.parse("1. f3 e5 2. g4 Qh4#")
    assert w.finished and "黒の勝ち" in w.status.text()
    w.parse("1. Nf3 Nf6 2. Ng1 Ng8 3. Nf3 Nf6 4. Ng1 Ng8")
    assert w.finished and '[Result "1/2-1/2"]' in w.text_for(True)
    assert '[Result "0-1"]' in Game.parse("1. e4 e5 0-1").pgn("A", "B")
    w.parse("8/7k/1K6/7Q/8/8/8/8 b - - 100 71")
    assert w.finished
    print("PASS promotion, mate, repetition, 50-move rule, results")
    # A player may resign or lose on time instead of claiming a draw.
    cycle = "1. Nf3 Nf6 2. Ng1 Ng8 3. Nf3 Nf6 4. Ng1 Ng8"
    w.parse(cycle + " 0-1")
    assert not w.finished and "0-1" in w.detail.text()
    assert w.text_for(True).strip().endswith("0-1")
    w.parse(cycle + " 5. e4 c5 1-0")
    keep = w.table.item(0, 1)
    w.jump(8)
    assert not w.finished and w.text_for(True).strip().endswith("*")
    click("d2")
    click("d4")
    assert keep is w.table.item(0, 1) and w.table.item(4, 1).text() == "d4"
    assert w.table.item(4, 2) is None and w.game.index == w.game.length == 9
    assert w.text_for(True).strip().endswith("d4 *")
    fen = "r3k2r/8/8/8/8/8/8/R3K2R b KQkq - 99 71"
    w.parse(f'[FEN "{fen}"]\n\n71... O-O 1-0')
    assert w.table.item(0, 0).text() == "71" and w.table.item(0, 1) is None
    assert w.table.item(0, 2).text() == "O-O"
    assert Game.parse(w.text_for(True)).import_result == "1-0"
    assert Game.parse("\ufeff" + fen).board.fen() == fen
    w.parse("{https://example.org} 1. e4 (1. e5) e5 2. Nf3 *")
    assert w.game.index == 3 and w.table.item(0, 1).text() == "e4"
    assert w.table.item(1, 2) is None and w.table.item(1, 1).text() == "Nf3"
    assert Game.parse("{https://site/a/b/c/d/e} 1. e4 *").index == 1
    # CR-only clipboard input, nested variations and escaped names. The
    # source tags belong to the recorded players, not to the review roles.
    tags = ('[Event "大会"]\r[Site "東京"]\r[Date "2026.01.02"]\r[Round "3"]\r'
            '[White "A\\"B"]\r[Black "C\\\\D"]\r[Result "0-1"]\r')
    w.parse(tags + '\r1. e4 (1. d4 (1. c4)) c5 0-1')
    before = w.text_for(True)
    assert w.game.index == 2 and before.startswith(tags.replace("\r", "\n"))
    assert Game.parse(before).import_roster == w.game.import_roster
    w.jump(1)
    assert '[Event "大会"]' in w.text_for(True) and w.text_for(True).strip().endswith("*")
    w.jump(2)
    assert w.text_for(True) == before
    w.jump(1)
    click("e7")
    click("e5")
    assert '[White "Player"]' in w.text_for(True) and '[Event "大会"]' not in w.text_for(True)
    assert w.text_for(True).strip().endswith("e5 *")
    print("PASS PGN roster, CR lines, nested variations, review and new branch")
    for invalid in (
        '1. e4 1-0 e5',
        '[Result "0-1"]\n\n1. e4 1-0',
        '[Result "0-1"]\n[Result "1-0"]\n\n1. e4 1-0',
        '[SetUp "1"]\n\n1. e4 *',
        '[SetUp "2"]\n\n1. e4 *',
        f'[SetUp "0"]\n[FEN "{fen}"]\n\n71... O-O *',
        "1. e4 (1. d4 (1. c4) d5 2. e5 1-0",
        "1. f3 e5 2. g4 Qh4# 1-0",
        '[FEN "8/7k/1K6/7Q/8/8/8/8 b - - 150 71"]\n\n71... Kg7 *',
        '[FEN "8/7k/1K6/8/8/8/8/8 b - - 0 71"]\n\n71... Kg7 *',
        "Nf3 Nf6 Ng1 Ng8 " * 4 + "e4 *",
        "8/5pk1/8/4p3/8/8/6K1/8 w - e6 4 23",
        "8/5pk1/3K4/4p3/8/8/8/8 w - e6 0 23",
        "1. e4 --",
        "1. e4 e5 2. e5",
        f'[FEN "{chess.STARTING_FEN[:-3]}65535 1"]\n\n1. e4 *',
        "Nf3 Nf6 Ng1 Ng8 " * 512 + "e4",
        "1. e4" + " " * 1000000,
    ):
        try:
            Game.parse(invalid)
        except ValueError:
            pass
        else:
            raise AssertionError(invalid[:80])
    print("PASS PGN claims, mainline bounds, black start and history cells")
    w.parse("Nf3 Nf6 Ng1 Ng8 " * 4 + "1/2-1/2")
    assert w.finished and "5回" in w.detail.text()
    try:
        w.game.commit(chess.Move.from_uci("e2e4"))
    except ValueError:
        assert w.game.index == 16
    else:
        raise AssertionError("Move committed after fivefold repetition")
    w.parse('[FEN "8/7k/1K6/7Q/8/8/8/8 b - - 149 71"]\n\n71... Kg7 1/2-1/2')
    assert w.finished and "75手" in w.detail.text()
    for text in (
        "1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Ba4 Nf6 5. O-O *",
        "1. f3 e5 2. g4 Qh4# 0-1",
        '[FEN "8/4P3/8/8/8/2k5/8/1K6 w - - 0 1"]\n\n1. e8=N 1/2-1/2',
        f'[FEN "{fen}"]\n\n71... O-O 72. O-O-O 1/2-1/2',
        "1. e4 a6 2. e5 d5 3. exd6 *",
    ):
        game = Game.parse(text)
        for i in range(game.length, -1, -1):
            game.jump(i)
            reference = chess.pgn.Game.from_board(game.board)
            reference.headers.update({"Event": "Kifu Chess", "White": 'a"b', "Black": "c\\d"})
            if not game.future:
                reference.headers["Result"] = game.import_result
            assert game.pgn('a"b', "c\\d") == str(reference) + "\n", text
    print("PASS automatic draws, contradictory results and cached SAN export at every ply")
    w.new.click()
    w.duration.setCurrentIndex(1)
    role(False, "Cerebrum")
    click("e2")
    click("e4")
    wait(lambda: w.game.index >= 2)
    w.undo.click()
    assert w.paused and w.game.index == 1
    QTest.qWait(220)
    assert w.game.index == 1
    w.redo.click()
    w.swap.click()
    assert w.roles == {True: "Cerebrum", False: ""} and not v.white_bottom
    key(Qt.Key_Space)
    wait(lambda: w.game.index == 3)
    role(False, "Stockfish")
    wait(lambda: w.game.index >= 8)
    w.toggle.click()
    assert w.paused and not w.error
    assert w.game.board.is_valid()
    print("PASS real human vs CPU, swap sides, CPU vs CPU and pause")
    w.new.click()
    wait(lambda: w.pending is not None)
    role(True, "")
    w.new.click()
    QTest.qWait(260)
    assert w.game.index == 0 and not w.error
    w.duration.setCurrentIndex(7)
    click("d2")
    click("d4")
    wait(lambda: w.pending is not None)
    w.undo.click()
    QTest.qWait(180)
    assert w.game.index == 0 and w.paused
    w.redo.click()
    assert w.game.index == 1 and w.paused
    dlg = Settings(w)
    dlg.paths["Stockfish"].setText("~missing-user-987654/file")
    dlg.accept()
    assert dlg.result() == 0
    dlg.paths["Stockfish"].setText("x" * 4097)
    dlg.accept()
    assert dlg.result() == 0
    print("PASS stale response discard, mid-search undo, invalid path")
    w.close()
    w2 = Window()
    assert w2.roles == {True: "", False: "Stockfish"} and not w2.view.white_bottom
    assert w2.duration.currentData() == 5000 and w2.paths == paths
    w2.close()
    print("PASS settings roundtrip")
finally:
    w.close()
    QTest.qWait(100)
    QTimer.singleShot(0, app.quit)
    app.exec_()
    tmp.cleanup()
