#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Kifu Chess. All play and position handling takes place on this machine."""

import json
import os
from pathlib import Path
import shutil
import sys

import chess
from PyQt5.QtCore import Qt, QSize, QStandardPaths, QTimer, QSaveFile, QIODevice
from PyQt5.QtGui import QColor, QKeySequence, QIcon, QPainter, QPen
from PyQt5.QtWidgets import (
    QAbstractItemView,
    QApplication,
    QComboBox,
    QDialog,
    QDialogButtonBox,
    QFileDialog,
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QHeaderView,
    QLabel,
    QLineEdit,
    QMenu,
    QMessageBox,
    QPlainTextEdit,
    QPushButton,
    QShortcut,
    QSpinBox,
    QTableWidget,
    QTableWidgetItem,
    QVBoxLayout,
    QWidget,
)
from board import BoardView, sprite, mark, GREEN, INK
from engine import Engine
from game import Game

HERE = Path(__file__).resolve().parent
SLOTS = ("Cerebrum", "Stockfish")
NAMES = {True: "白", False: "黒"}
TIMES = (50, 100, 300, 500, 1000, 2000, 3000, 5000, 10000, 30000, 60000)
STYLE = """
QWidget { font-size:14px; color:#192c34; }
QWidget#window, QDialog { background:#f2f5f3; }
QLabel { background:transparent; }
QLabel#brand { font-size:21px; font-weight:700; }
QLabel#title { font-size:20px; font-weight:700; }
QLabel#side { font-size:17px; font-weight:700; }
QLabel#muted { color:#516660; font-size:13px; }
QLabel#tag { color:#fff; background:#126654; font-weight:600; padding:3px 11px; border-radius:11px; }
QFrame#panel { background:white; border:1px solid #dce4df; border-radius:12px; }
QPushButton, QComboBox, QLineEdit, QSpinBox, QPlainTextEdit {
    background:white; border:1px solid #ccd8d1; border-radius:7px; padding:5px 11px; min-height:22px; }
QComboBox { padding-right:22px; font-weight:600; }
QComboBox::drop-down { width:23px; border:none; }
QComboBox QAbstractItemView, QMenu { background:white; selection-background-color:#d8eee5; selection-color:#192c34; }
QMenu::item { padding:7px 20px; }
QMenu::item:selected { background:#d8eee5; }
QPushButton:hover, QComboBox:hover { border-color:#478875; background:#eaf4ef; }
QPushButton:pressed { background:#cce7da; }
QPushButton:disabled { background:#eff3f1; color:#84928d; border-color:#e0e7e3; }
QPushButton#primary:enabled { background:#126654; border-color:#126654; color:white; font-weight:600; }
QPushButton#primary:hover:enabled { background:#0d5344; }
QTableWidget { background:white; alternate-background-color:#f5f8f6; border:0; font-size:15px; }
QHeaderView::section { font-weight:600; font-size:13px; color:#536862; padding:4px; border:0; background:#edf2ef; }
QToolTip { color:#fff; background:#253735; border:0; padding:4px; }
"""


def executable(path):
    try:
        return bool(path) and Path(path).is_file() and os.access(path, os.X_OK)
    except (OSError, ValueError):
        # A stale setting or an overlong pasted name must not abort a Qt slot.
        return False


def discover(slot):
    name = slot.lower()
    paths = [
        HERE / name,
        HERE.parent / "bin" / name,
        HERE.parent / name,
        Path("/usr/games") / name,
        Path("/usr/local/bin") / name,
        Path("/usr/bin") / name,
        shutil.which(name),
    ]
    return next((str(p) for p in paths if executable(p)), "")


def label(text, kind=""):
    l = QLabel(text)
    l.setTextFormat(Qt.PlainText)
    if kind:
        l.setObjectName(kind)
    return l


def button(text, action=None, hint=""):
    b = QPushButton(text)
    b.setCursor(Qt.PointingHandCursor)
    if action:
        b.clicked.connect(action)
    if hint:
        b.setToolTip(hint)
    b.setFocusPolicy(Qt.NoFocus)
    return b


def box(parent, vertical=True, pad=0, gap=8):
    layout = (QVBoxLayout if vertical else QHBoxLayout)(parent)
    layout.setContentsMargins(pad, pad, pad, pad)
    layout.setSpacing(gap)
    return layout


def dialog_buttons(dialog, ok="保存"):
    buttons = QDialogButtonBox(QDialogButtonBox.Ok | QDialogButtonBox.Cancel)
    buttons.button(QDialogButtonBox.Ok).setText(ok)
    buttons.button(QDialogButtonBox.Ok).setObjectName("primary")
    buttons.button(QDialogButtonBox.Cancel).setText("キャンセル")
    buttons.accepted.connect(dialog.accept)
    buttons.rejected.connect(dialog.reject)
    return buttons


class Choice(QComboBox):
    def __init__(self):
        super().__init__()
        self.setCursor(Qt.PointingHandCursor)

    def paintEvent(self, event):
        super().paintEvent(event)
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing)
        p.setPen(QPen(QColor(GREEN), 2, Qt.SolidLine, Qt.RoundCap, Qt.RoundJoin))
        x, y = self.width() - 16, self.height() // 2
        p.drawLine(x - 4, y - 2, x, y + 2)
        p.drawLine(x, y + 2, x + 4, y - 2)
        p.end()

    def wheelEvent(self, event):
        event.ignore()


class Settings(QDialog):
    def __init__(self, window, focus=None):
        super().__init__(window)
        self.setWindowTitle("エンジン設定")
        self.resize(530, 310)
        outer = box(self, pad=20, gap=12)
        outer.addWidget(label("エンジン設定", "title"))
        outer.addWidget(label("利用するエンジンの実行ファイルを選択。空欄は自動検出。", "muted"))
        grid = QGridLayout()
        grid.setSpacing(9)
        outer.addLayout(grid)
        self.paths = {}
        for row, s in enumerate(SLOTS):
            grid.addWidget(label(s), row, 0)
            field = QLineEdit(window.paths[s])
            field.setPlaceholderText("未設定")
            field.setClearButtonEnabled(True)
            field.setCursorPosition(0)
            self.paths[s] = field
            grid.addWidget(field, row, 1)
            grid.addWidget(button("選択…", lambda _, slot=s: self.browse(slot)), row, 2)
        for row, (title, maximum, value) in enumerate(
            (
                ("スレッド数", min(os.cpu_count() or 1, 128), window.threads),
                ("ハッシュ", 2048, window.hash_mb),
            ),
            2,
        ):
            spin = QSpinBox()
            spin.setRange(1, maximum)
            spin.setValue(value)
            spin.setFixedWidth(122)
            grid.addWidget(label(title), row, 0)
            grid.addWidget(spin, row, 1, Qt.AlignLeft)
            if row == 2:
                self.threads = spin
            else:
                self.hash_mb = spin
                spin.setSuffix(" MB")
        self.note = label(
            "Stockfish は Debian なら sudo apt install stockfish で追加可能。", "muted"
        )
        self.note.setWordWrap(True)
        outer.addWidget(self.note)
        outer.addWidget(dialog_buttons(self))
        if focus:
            self.paths[focus].setFocus()
            self.note.setText(f"{focus} が見つからないため、実行ファイルを選択。")

    def browse(self, s):
        path, _ = QFileDialog.getOpenFileName(
            self, s + " の実行ファイル", self.paths[s].text() or str(Path.home())
        )
        if path:
            self.paths[s].setText(path)

    def accept(self):
        self.files = {}
        for slot, edit in self.paths.items():
            value = edit.text().strip()
            try:
                path = str(Path(value).expanduser().absolute()) if value else discover(slot)
            except (OSError, RuntimeError, ValueError):
                self.note.setText("実行ファイルへのパスを確認。")
                edit.setFocus()
                return
            if path and not executable(path):
                self.note.setText(
                    slot + " のファイルと実行権限を確認。使わない場合は空欄に変更。"
                )
                edit.setFocus()
                return
            self.files[slot] = path
        super().accept()


class Player(QFrame):
    def __init__(self, side, parent):
        super().__init__(parent)
        layout = box(self, False, 0, 9)
        icon = label("")
        icon.setPixmap(sprite("K" if side else "k", 34))
        layout.addWidget(icon)
        layout.addWidget(label(NAMES[side], "side"))
        self.role = Choice()
        self.role.setFocusPolicy(Qt.ClickFocus)
        self.role.setAccessibleName(NAMES[side] + "の担当")
        self.role.addItem("プレイヤー", "")
        for slot in SLOTS:
            self.role.addItem("CPU  ·  " + slot, slot)
        self.role.setMinimumWidth(177)
        layout.addWidget(self.role)
        layout.addStretch()
        self.tag = label("手番", "tag")
        layout.addWidget(self.tag, 0, Qt.AlignVCenter)


class Arena(QWidget):
    """Keep the two player controls aligned with the visible edges of the board."""

    def __init__(self):
        super().__init__()
        self.view = BoardView()
        self.view.setParent(self)
        self.players = {s: Player(s, self) for s in NAMES}
        self.setMinimumSize(360, 466)

    def resizeEvent(self, event):
        self.arrange()

    def arrange(self):
        size = min(self.width(), self.height() - 98) // 8 * 8
        x, y = (self.width() - size) // 2, (self.height() - size) // 2
        self.view.setGeometry(x, y, size, size)
        for side, bar in self.players.items():
            bar.setGeometry(
                x, y + size + 7 if side == self.view.white_bottom else y - 49, size, 42
            )


class Window(QWidget):
    def __init__(self):
        super().__init__()
        self.setObjectName("window")
        self.setWindowTitle("Kifu Chess")
        self.setWindowIcon(mark())
        self.resize(955, 760)
        self.store = (
            Path(QStandardPaths.writableLocation(QStandardPaths.AppConfigLocation))
            / "settings.json"
        )
        try:
            cfg = json.loads(self.store.read_text(encoding="utf8"))
            if not isinstance(cfg, dict):
                cfg = {}
        except (OSError, ValueError, RecursionError):
            cfg = {}

        def number(key, default, limit):
            v = cfg.get(key)
            return v if type(v) == int and 1 <= v <= limit else default

        self.threads = number("threads", 1, min(os.cpu_count() or 1, 128))
        self.hash_mb = number("hash", 64, 2048)
        self.paths = {
            s: cfg[s] if isinstance(cfg.get(s), str) and executable(cfg[s]) else discover(s)
            for s in SLOTS
        }
        self.game = Game()
        self.paused = False
        self.workers = {}
        self.pending = None
        self.error = ""
        self.last_info = ""
        self.finished = False
        self.closing = False
        layout = box(self, pad=18, gap=12)
        layout.setContentsMargins(20, 14, 20, 16)
        top = box(None, False)
        layout.addLayout(top)
        logo = label("")
        logo.setPixmap(mark().pixmap(33, 33))
        top.addWidget(logo)
        top.addWidget(label("Kifu Chess", "brand"))
        top.addStretch()
        self.new = button("＋ 新規対局", self.new_game, "Ctrl+N")
        self.flip = button("盤を反転  (F)", self.rotate, "F")
        self.swap = button("担当を交換", self.swap_roles, "白と黒の担当だけを入れ替える")
        self.settings = button("エンジン設定", lambda: self.configure())
        for btn in (self.new, self.flip, self.swap, self.settings):
            top.addWidget(btn)

        body = box(None, False, gap=20)
        layout.addLayout(body, 1)
        self.arena = Arena()
        body.addWidget(self.arena, 1)
        self.view = self.arena.view
        self.view.white_bottom = cfg.get("white_bottom") is not False
        self.view.choose.connect(self.manual)
        self.players = self.arena.players
        default_black = next((s for s in SLOTS if self.paths[s]), "")
        for s, bar in self.players.items():
            role = cfg.get(NAMES[s], "" if s else default_black)
            bar.role.setCurrentIndex(
                bar.role.findData(role) if role in SLOTS and self.paths[role] else 0
            )
            bar.role.currentIndexChanged.connect(lambda i, side=s: self.role_changed(side))
        self.roles = {s: bar.role.currentData() for s, bar in self.players.items()}
        # Never let two saved CPU roles start an unattended game on launch.
        self.paused = all(self.roles.values())

        rail = QWidget()
        rail.setFixedWidth(292)
        body.addWidget(rail)
        column = box(rail, gap=12)
        control = QFrame()
        control.setObjectName("panel")
        column.addWidget(control)
        group = box(control, pad=15, gap=8)
        self.status = label("", "title")
        group.addWidget(self.status)
        self.detail = label("", "muted")
        self.detail.setWordWrap(True)
        group.addWidget(self.detail)
        row = box(None, False)
        group.addLayout(row)
        row.addWidget(label("CPU の思考時間"))
        row.addStretch()
        self.duration = Choice()
        self.duration.setMinimumWidth(100)
        self.duration.setFocusPolicy(Qt.ClickFocus)
        for ms in TIMES:
            self.duration.addItem(f"{ms/1000:g} 秒", ms)
        ms = number("ms", 1000, 60000)
        self.duration.setCurrentIndex(self.duration.findData(ms if ms in TIMES else 1000))
        self.duration.currentIndexChanged.connect(self.duration_changed)
        row.addWidget(self.duration)
        self.toggle = button("", self.pause, "Space")
        self.toggle.setObjectName("primary")
        group.addWidget(self.toggle)
        history = QFrame()
        history.setObjectName("panel")
        column.addWidget(history, 1)
        stack = box(history, pad=13, gap=9)
        head = box(None, False)
        stack.addLayout(head)
        head.addWidget(label("棋譜", "side"))
        head.addStretch()
        self.step = label("", "muted")
        head.addWidget(self.step)
        self._table_index = self._table_length = 0
        self.table = QTableWidget(0, 3)
        t = self.table
        t.setHorizontalHeaderLabels(["手数", "白", "黒"])
        t.horizontalHeader().setSectionResizeMode(QHeaderView.Stretch)
        t.horizontalHeader().setSectionResizeMode(0, QHeaderView.Fixed)
        t.setColumnWidth(0, 52)
        t.verticalHeader().hide()
        t.verticalHeader().setDefaultSectionSize(31)
        t.setShowGrid(False)
        t.setAlternatingRowColors(True)
        t.setFocusPolicy(Qt.NoFocus)
        t.setSelectionMode(QAbstractItemView.NoSelection)
        t.setEditTriggers(QAbstractItemView.NoEditTriggers)
        t.setCursor(Qt.PointingHandCursor)
        t.cellClicked.connect(self.visit)
        t.setMinimumSize(120, 96)
        stack.addWidget(t, 1)
        self.empty = label("最初の一手を指すと\nここに棋譜が残る", "muted")
        self.empty.setAlignment(Qt.AlignCenter)
        self.empty.setParent(t.viewport())
        self.empty.setAttribute(Qt.WA_TransparentForMouseEvents)
        self.empty.adjustSize()
        nav = box(None, False)
        stack.addLayout(nav)
        self.undo = button("←  戻す", lambda: self.jump(self.game.index - 1), "←  /  Ctrl+Z")
        self.redo = button("進む  →", lambda: self.jump(self.game.index + 1), "→  /  Ctrl+Y")
        nav.addWidget(self.undo)
        nav.addWidget(self.redo)
        menu = button("棋譜・局面の読み書き")
        pop = QMenu(menu)
        for text, func in [
            ("FEN / PGN を貼り付け…", self.load),
            ("ファイルを開く…", self.open_file),
            ("局面をコピー  (FEN)", lambda: self.copy(False)),
            ("棋譜をコピー  (PGN)", lambda: self.copy(True)),
            ("棋譜を保存…", self.save_game),
        ]:
            pop.addAction(text, func)
        menu.setMenu(pop)
        column.addWidget(menu)
        for keys, action in [
            (("F",), self.rotate),
            (("Space",), self.toggle.click),
            (("Left", "Ctrl+Z"), self.undo.click),
            (("Right", "Ctrl+Y", "Ctrl+Shift+Z"), self.redo.click),
            (("Ctrl+N",), self.new_game),
            (("Ctrl+S",), self.save_game),
            (("Ctrl+O",), self.open_file),
            (("Home",), lambda: self.jump(0)),
            (("End",), lambda: self.jump(self.game.length)),
        ]:
            for key in keys:
                QShortcut(QKeySequence(key), self, activated=action)
        self.refresh()
        screen = QApplication.primaryScreen().availableGeometry()
        self.resize(min(955, screen.width() - 30), min(760, screen.height() - 70))

    def save_preferences(self):
        cfg = {
            **self.paths,
            **{NAMES[s]: v for s, v in self.roles.items()},
            "threads": self.threads,
            "hash": self.hash_mb,
            "ms": self.duration.currentData(),
            "white_bottom": self.view.white_bottom,
        }
        try:
            self.store.parent.mkdir(parents=True, exist_ok=True)
            fp = QSaveFile(str(self.store))
            if fp.open(QIODevice.WriteOnly):
                fp.write(json.dumps(cfg, ensure_ascii=False, indent=2).encode())
                fp.commit()
        except OSError:
            pass

    def rotate(self):
        self.view.white_bottom = not self.view.white_bottom
        self.arena.arrange()
        self.view.reset()
        self.save_preferences()

    def swap_roles(self):
        self.stop()
        self.roles[True], self.roles[False] = self.roles[False], self.roles[True]
        for s in NAMES:
            self.reflect(s)
        self.save_preferences()
        self.refresh()

    def configure(self, focus=None):
        dialog = Settings(self, focus)
        if dialog.exec_() != QDialog.Accepted:
            return False
        self.stop()
        self.paths = dialog.files
        self.threads = dialog.threads.value()
        self.hash_mb = dialog.hash_mb.value()
        for side, slot in self.roles.items():
            if slot and not self.paths[slot]:
                self.roles[side] = ""
                self.reflect(side)
        if not any(self.roles.values()):
            self.paused = False
        self.save_preferences()
        self.refresh()
        return True

    def reflect(self, side):
        c = self.players[side].role
        c.blockSignals(True)
        c.setCurrentIndex(c.findData(self.roles[side]))
        c.blockSignals(False)

    def role_changed(self, side):
        wish = self.players[side].role.currentData()
        if wish and not executable(self.paths[wish]):
            self.reflect(side)
            if not self.configure(wish) or not executable(self.paths[wish]):
                return
        self.stop()
        self.roles[side] = wish
        self.reflect(side)
        if not any(self.roles.values()):
            self.paused = False
        self.save_preferences()
        self.refresh()

    def duration_changed(self):
        self.stop()
        self.save_preferences()
        self.refresh()

    def stop(self):
        self.pending = None
        for worker in self.workers.values():
            worker.shutdown()
            worker.deleteLater()
        self.workers.clear()
        self.error = self.last_info = ""

    def pause(self):
        if self.finished or not any(self.roles.values()):
            return
        self.stop()
        self.paused = not self.paused
        self.refresh()

    def new_game(self):
        self.replace(Game(), False)

    def replace(self, game, review=True):
        self.stop()
        self.game = game
        self.table.setRowCount(0)
        self._table_index = self._table_length = 0
        self.paused = review and any(self.roles.values())
        self.refresh()

    def manual(self, source, target):
        if not self.view.enabled or self.finished:
            return
        b = self.game.board
        candidates = [
            m for m in b.legal_moves if m.from_square == source and m.to_square == target
        ]
        if not candidates:
            return
        if len(candidates) == 1:
            m = candidates[0]
        else:
            dialog = QDialog(self)
            dialog.setWindowTitle("昇格する駒を選択")
            row = box(dialog, False, pad=12)
            choice = []
            for m in candidates:
                icon = QIcon(sprite(chess.Piece(m.promotion, b.turn).symbol(), 48))
                p = button("")
                p.setIcon(icon)
                p.setIconSize(QSize(48, 48))
                p.clicked.connect(lambda _, m=m: (choice.append(m), dialog.accept()))
                row.addWidget(p)
            if dialog.exec_() != QDialog.Accepted or not choice:
                return
            m = choice[0]
        self.game.commit(m)
        self.last_info = ""
        self.refresh()

    def visit(self, row, col):
        item = self.table.item(row, col)
        if item and item.data(Qt.UserRole) is not None:
            self.jump(item.data(Qt.UserRole))

    def jump(self, index):
        if not 0 <= index <= self.game.length:
            return
        self.stop()
        self.game.jump(index)
        self.paused = any(self.roles.values())
        self.refresh()

    def redraw_list(self):
        t = self.table
        t.setUpdatesEnabled(False)
        length, index = self.game.length, self.game.index
        offset = int(length and not self.game.line[0][1])
        rows = (length + offset + 1) // 2 if length else 0
        t.setRowCount(rows)
        if length < self._table_length and rows and (length + offset) % 2:
            t.takeItem(rows - 1, 2)  # shortened line ends after White
        # Only the old and new highlights, the plies between them, and any
        # new cells can change. This includes a branch of unchanged length.
        start = max(0, min(self._table_index, index) - 1)
        stop = max(self._table_index, index) if index != self._table_index else start
        if length > self._table_length:
            stop = length
        self._table_index, self._table_length = index, length
        for n, side, san, ply in self.game.line[start:stop]:
            row = (ply - 1 + offset) // 2
            if (side or ply == 1) and not t.item(row, 0):
                num = QTableWidgetItem(str(n))
                num.setTextAlignment(Qt.AlignCenter)
                num.setForeground(QColor("#687a74"))
                num.setData(Qt.UserRole, ply - 1)
                t.setItem(row, 0, num)
            item = QTableWidgetItem(san)
            item.setTextAlignment(Qt.AlignCenter)
            item.setData(Qt.UserRole, ply)
            if ply == index:
                item.setBackground(QColor(GREEN))
                item.setForeground(QColor("white"))
            if ply > index:
                item.setForeground(QColor("#80928b"))
            t.setItem(row, 1 if side else 2, item)
        t.setUpdatesEnabled(True)
        self.empty.setVisible(length == 0)
        if index:
            QTimer.singleShot(0, self.reveal_current)
        else:
            t.scrollToTop()
        self.center_hint()

    def center_hint(self):
        area = self.table.viewport()
        self.empty.move(
            (area.width() - self.empty.width()) // 2,
            max(4, (area.height() - self.empty.height()) // 2),
        )

    def resizeEvent(self, event):
        self.center_hint()
        QTimer.singleShot(0, self.center_hint)
        if self.game.index:
            QTimer.singleShot(0, self.reveal_current)

    def reveal_current(self):
        if not self.game.index:
            return
        row = (self.game.index - 1 + (not self.game.line[0][1])) // 2
        current = self.table.item(row, 1 if not self.game.board.turn else 2)
        if current:
            self.table.doItemsLayout()
            self.table.scrollToItem(current, QAbstractItemView.PositionAtCenter)

    def refresh(self):
        b = self.game.board
        self.view.board = b
        turn = b.turn
        who = NAMES[turn]
        outcome = self.game.outcome()
        self.finished = bool(outcome)
        auto = any(self.roles.values())
        cpu = bool(self.roles[turn]) and not self.paused
        self.view.enabled = not self.finished and not cpu
        self.view.reset()
        for s, player in self.players.items():
            player.tag.setVisible(not self.finished and turn == s)
            player.tag.setText("思考中" if cpu else "手番")
        if outcome:
            term = outcome.termination
            self.status.setText(
                NAMES[outcome.winner] + "の勝ち" if outcome.winner is not None else "引き分け"
            )
            self.detail.setText(
                {
                    chess.Termination.CHECKMATE: "チェックメイト",
                    chess.Termination.STALEMATE: "ステイルメイト",
                    chess.Termination.INSUFFICIENT_MATERIAL: "メイトに必要な駒が不足",
                    chess.Termination.FIFTY_MOVES: "50手ルール",
                    chess.Termination.THREEFOLD_REPETITION: "同一局面が3回出現",
                    chess.Termination.SEVENTYFIVE_MOVES: "75手ルール",
                    chess.Termination.FIVEFOLD_REPETITION: "同一局面が5回出現",
                }.get(term, outcome.result())
            )
        else:
            self.status.setText(who + "の手番" + ("   チェック" if b.is_check() else ""))
            self.detail.setText(
                self.error
                or (
                    "一時停止中。両側とも手動で操作可"
                    if self.paused
                    else (
                        self.roles[turn] + " が思考中…"
                        if cpu
                        else self.last_info or "駒と移動先を順に選択"
                    )
                )
            )
            if (not cpu and not self.error and not self.game.future
                    and self.game.import_result != "*"):
                self.detail.setText(f"PGN の結果 {self.game.import_result}。着手すると続きを編集")
        self.toggle.setText(
            "対局終了"
            if self.finished
            else (
                "CPU を再開"
                if self.paused
                else "CPU を一時停止" if auto else "両側ともプレイヤー"
            )
        )
        self.toggle.setEnabled(not self.finished and auto)
        self.swap.setEnabled(self.roles[True] != self.roles[False])
        self.step.setText(f"{self.game.index} / {self.game.length} 手")
        self.undo.setEnabled(self.game.index > 0)
        self.redo.setEnabled(self.game.index < self.game.length)
        self.redraw_list()
        if cpu and not self.finished:
            QTimer.singleShot(0, self.think)

    def think(self):
        b = self.game.board
        s = b.turn
        if (
            self.closing
            or self.paused
            or self.finished
            or self.pending is not None
            or not self.roles[s]
        ):
            return
        self.pending = (s, self.game, self.game.index, b.fen())
        worker = self.workers.get(s)
        if not worker:
            worker = Engine(self)
            self.workers[s] = worker
            worker.move.connect(lambda uci: self.moved(s, worker, uci))
            worker.failed.connect(lambda message: self.failed(s, worker, message))
            worker.info.connect(lambda info: self.analysis(s, worker, info))
            worker.start(self.paths[self.roles[s]], self.threads, self.hash_mb)
        worker.play(b, self.duration.currentData())

    def valid(self, s, worker, *, check_fen=True):
        # Each move must match the requested FEN. Interim depth messages
        # only update a label; don't serialize the board again for each one.
        return (
            self.workers.get(s) is worker
            and not self.closing
            and self.pending is not None
            and self.pending[:3] == (s, self.game, self.game.index)
            and (not check_fen or self.pending[3] == self.game.board.fen())
        )

    def analysis(self, s, worker, info):
        if self.valid(s, worker, check_fen=False):
            self.last_info = info + "  (白視点)"
            self.detail.setText(self.last_info)

    def moved(self, s, worker, uci):
        if not self.valid(s, worker):
            return
        try:
            self.game.commit(chess.Move.from_uci(uci))
        except ValueError:
            self.failed(s, worker, "エンジンから不正な着手")
            return
        self.pending = None
        self.refresh()

    def failed(self, s, worker, message):
        if self.closing or self.workers.get(s) is not worker:
            return
        self.stop()
        self.paused = True
        self.error = message[:95]
        self.refresh()

    def text_for(self, pgn):
        if pgn:
            return self.game.pgn(self.roles[True] or "Player", self.roles[False] or "Player",
                                 keep_roster=True)
        return self.game.board.fen(en_passant="fen")

    def copy(self, pgn):
        QApplication.clipboard().setText(self.text_for(pgn))

    def load(self):
        dialog = QDialog(self)
        dialog.setWindowTitle("局面・棋譜の読み込み")
        layout = box(dialog, pad=16, gap=12)
        layout.addWidget(label("FEN または PGN を貼り付け", "side"))
        edit = QPlainTextEdit()
        edit.setMinimumSize(450, 165)
        layout.addWidget(edit)
        layout.addWidget(dialog_buttons(dialog, "読み込む"))
        if dialog.exec_() == QDialog.Accepted:
            self.parse(edit.toPlainText())

    def parse(self, text):
        try:
            game = Game.parse(text)
        except (
            ValueError,
            TypeError,
            IndexError,
            KeyError,
            RecursionError,
            OverflowError,
            AssertionError,
        ):
            QMessageBox.warning(self, "読み込みエラー", "通常チェスの FEN または PGN を確認。")
            return
        self.replace(game)

    def open_file(self):
        path, _ = QFileDialog.getOpenFileName(
            self, "局面・棋譜を開く", "", "チェス (*.pgn *.fen *.txt);;すべて (*)"
        )
        if path:
            try:
                with open(path, encoding="utf-8-sig") as f:
                    self.parse(f.read(1000001))
            except (OSError, UnicodeError) as e:
                QMessageBox.warning(self, "読み込みエラー", str(e))

    def save_game(self):
        data = self.text_for(True).encode()
        path, _ = QFileDialog.getSaveFileName(self, "棋譜を保存", "game.pgn", "PGN (*.pgn)")
        if path:
            fp = QSaveFile(path)
            if not fp.open(QIODevice.WriteOnly) or fp.write(data) != len(data) or not fp.commit():
                QMessageBox.warning(self, "保存エラー", fp.errorString())

    def closeEvent(self, event):
        self.closing = True
        self.save_preferences()
        workers = list(self.workers.values())
        self.stop()
        for worker in workers:
            worker.wait_for_exit()
        event.accept()


def application():
    app = QApplication(sys.argv)
    app.setApplicationName("kifu-chess")
    app.setApplicationDisplayName("Kifu Chess")
    app.setDesktopFileName("kifu-chess")
    app.setStyle("Fusion")
    app.setStyleSheet(STYLE)
    return app


if __name__ == "__main__":
    app = application()
    win = Window()
    win.show()
    sys.exit(app.exec_())
