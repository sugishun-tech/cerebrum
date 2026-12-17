# SPDX-License-Identifier: GPL-3.0-or-later
"""GUI-thread UCI client. All I/O uses the Qt event loop, including shutdown."""

from __future__ import annotations

import os
from pathlib import Path
import re
import shutil

import chess
from PyQt5.QtCore import QCoreApplication, QObject, QProcess, Qt, QTimer, pyqtSignal


class _Child(QProcess):
    """Let a retiring engine exit even if the window drops its Engine handle."""

    def __init__(self):
        app = QCoreApplication.instance()
        super().__init__(app)
        self.retiring = False
        self.reaper = QTimer(self)
        self.reaper.setSingleShot(True)
        self.reaper.timeout.connect(self.kill)
        self.started.connect(self._on_started)
        self.finished.connect(self.deleteLater)
        app.aboutToQuit.connect(self.finish)

    def _on_started(self):
        if self.retiring:
            self._quit()

    def _quit(self):
        self.write(b"stop\nquit\n")
        self.closeWriteChannel()

    def retire(self):
        if self.retiring:
            return
        self.retiring = True
        if self.state() == self.NotRunning:
            self.deleteLater()
            return
        if self.state() == self.Running:
            self._quit()
        self.reaper.start(1000)

    def finish(self, ms=500):
        """Bounded final join, used only when the Qt event loop is exiting."""
        self.retire()
        if self.state() != self.NotRunning and not self.waitForFinished(ms):
            self.kill()
            self.waitForFinished(500)


def _position(board: chess.Board) -> str:
    # Preserve repetitions even after loading a PGN with a custom initial FEN.
    root = board.root()
    fen = root.fen(shredder=board.chess960, en_passant="fen")
    pos = "startpos" if fen == chess.STARTING_FEN else "fen " + fen
    if board.move_stack:
        pos += " moves " + " ".join(m.uci() for m in board.move_stack)
    return "position " + pos


def _summary(line: str, turn: chess.Color) -> str:
    # A UCI string consumes the rest of the line even after other fields.
    # Its text must not invent an evaluation or change the PV/bound.
    line = line.partition(" string ")[0]
    if not line.startswith("info "):
        return ""
    pv = re.search(r"\bmultipv\s+(\d+)\b", line)
    if pv and pv[1] != "1":
        return ""
    depth = re.search(r"\bdepth\s+(\d{1,4})\b", line)
    score = re.search(r"\bscore\s+(cp|mate)\s+([+-]?\d{1,9})\b", line)
    if not depth or not score or "lowerbound" in line or "upperbound" in line:
        return ""
    value = int(score[2]) * (1 if turn == chess.WHITE else -1)
    text = f"#{value:+d}" if score[1] == "mate" else f"{value / 100:+.2f}"
    return f"深さ {depth[1]}  ·  {text}"


class Engine(QObject):
    """One UCI process per side. All signals are emitted in the owning UI thread.

    Call start once. play snapshots the full board and supersedes any older
    request. shutdown is permanent, idempotent, and never waits on an engine.
    """

    ready = pyqtSignal(str)
    move = pyqtSignal(str)
    info = pyqtSignal(str)
    failed = pyqtSignal(str)

    CONNECT_MS = 20000
    GRACE_MS = 3000
    STOP_MS = 2000
    MAX_LINE = 1024 * 1024

    def __init__(self, parent=None):
        super().__init__(parent)
        self._proc = _Child()
        self.destroyed.connect(self._proc.retire)
        self._proc.started.connect(self._started)
        self._proc.readyReadStandardOutput.connect(self._stdout)
        self._proc.readyReadStandardError.connect(self._stderr)
        self._proc.errorOccurred.connect(self._error)
        self._proc.finished.connect(self._finished)
        self._timer = QTimer(self)
        self._timer.setSingleShot(True)
        self._timer.setTimerType(Qt.PreciseTimer)
        self._timer.timeout.connect(self._timeout)
        self._state = "new"
        self._pending: tuple[chess.Board, str, int] | None = None
        self._board: chess.Board | None = None
        self._buffer = bytearray()
        self._err = b""
        self._options: dict[str, str] = {}
        self._chess960 = False
        self._last_info = ""

    def start(self, path: str, threads: int, hash_mb: int):
        if self._state != "new":
            return
        path = os.path.expanduser(os.fspath(path))
        # No shell or argument splitting. Paths with spaces are supported.
        if not os.path.dirname(path):
            path = shutil.which(path) or path
        path = os.path.abspath(path)
        self._name = Path(path).name
        self._threads = max(1, int(threads))
        self._hash = max(1, int(hash_mb))
        self._state = "starting"
        self._timer.start(self.CONNECT_MS)
        self._proc.setWorkingDirectory(os.path.dirname(path))
        self._proc.start(path, [])

    def play(self, board: chess.Board, ms: int):
        if self._state == "closed":
            return
        if not board.is_valid() or board.is_game_over() or any(not m for m in board.move_stack):
            self._fail("この局面では対局を続けられない")
            return
        # Freeze the UCI history now. Only the final position is needed
        # to validate bestmove, so don't clone every Move in a long game.
        self._pending = (
            board.copy(stack=False), _position(board), max(1, min(int(ms), 2_000_000_000))
        )
        if self._state in ("thinking", "overtime"):
            self._state = "discard"
            self._timer.start(self.STOP_MS)
            self._send("stop")
        elif self._state == "idle":
            self._dispatch()

    def shutdown(self):
        if self._state == "closed":
            return
        self._state = "closed"
        self._timer.stop()
        self._board = self._pending = None
        self._proc.retire()

    def wait_for_exit(self, ms=500):
        """Optional deterministic cleanup for tests or final window close."""
        self.shutdown()
        try:
            self._proc.finish(ms)
        except RuntimeError:  # Already reaped by the Qt event loop.
            pass

    def _fail(self, message):
        if self._state == "closed":
            return
        detail = self._err.decode("utf-8", "replace").strip().splitlines()
        self.shutdown()
        self.failed.emit(message + (f"（{detail[-1][:140]}）" if detail else ""))

    def _error(self, code):
        if self._state == "closed" or self._proc.retiring:
            return
        if code == QProcess.FailedToStart:
            self._fail(f"{self._name} を起動できない。ファイルと実行権限を確認してほしい")
        elif code == QProcess.Crashed:
            self._fail(f"{self._name} が異常終了した")
        else:
            self._fail(f"{self._name} との通信に失敗した")

    def _finished(self, code, status):
        if self._state != "closed" and not self._proc.retiring:
            self._fail(f"{self._name} が終了した（終了コード {code}）")

    def _timeout(self):
        if self._state == "thinking":
            self._state = "overtime"
            self._timer.start(self.STOP_MS)
            self._send("stop")
        elif self._state in ("overtime", "discard"):
            self._fail(f"{self._name} が探索停止に応答しなかった")
        elif self._state not in ("closed", "idle"):
            self._fail(f"{self._name} から UCI の応答がない")

    def _send(self, cmd):
        data = (cmd + "\n").encode("utf-8")
        if self._state != "closed" and self._proc.write(data) != len(data):
            self._fail(f"{self._name} にコマンドを送信できない")

    def _started(self):
        if self._state == "starting":
            self._state = "uci"
            self._send("uci")

    def _stderr(self):
        self._err = (self._err + bytes(self._proc.readAllStandardError()))[-1024:]

    def _stdout(self):
        self._buffer.extend(self._proc.readAllStandardOutput())
        if self._state == "closed" or self._proc.retiring:
            self._buffer.clear()
            return
        lines = self._buffer.split(b"\n")
        self._buffer = lines.pop()
        if len(self._buffer) > self.MAX_LINE:
            self._fail("エンジンからの応答が長すぎる")
            return
        for data in lines:
            if self._state == "closed":
                return
            if len(data) > self.MAX_LINE:
                self._fail("エンジンからの応答が長すぎる")
                return
            self._line(data.decode("utf-8", "replace").strip())

    def _configure(self):
        commands = []
        for name, value in (("Threads", self._threads), ("Hash", self._hash)):
            spec = self._options.get(name.lower(), "")
            if not spec.startswith("spin"):
                continue
            for key, bound in (("min", max), ("max", min)):
                match = re.search(rf"\b{key}\s+(\d{{1,10}})\b", spec)
                if match:
                    value = bound(value, int(match[1]))
            commands.append(f"setoption name {name} value {value}")
        self._state = "sync"
        self._timer.start(self.CONNECT_MS)
        self._send("\n".join(commands + ["ucinewgame", "isready"]))

    def _dispatch(self):
        if self._state != "idle" or self._pending is None:
            return
        chess960 = self._pending[0].chess960
        command = ""
        if chess960 != self._chess960:
            if "uci_chess960" not in self._options:
                self._fail(f"{self._name} は Chess960 に対応していない")
                return
            self._chess960 = chess960
            command = f"setoption name UCI_Chess960 value {str(chess960).lower()}\nucinewgame\n"
        # readyok is a barrier between searches. An old bestmove cannot be
        # mistaken for the reply to a position that hasn't been sent yet.
        self._state = "barrier"
        self._timer.start(self.CONNECT_MS)
        self._send(command + "isready")

    def _line(self, line):
        # UCI allows tabs and runs of whitespace between tokens. This
        # also applies to errors that should suppress a stale bestmove.
        if "\t" in line or "  " in line:
            line = " ".join(line.split())
        if self._state == "uci":
            if line.startswith("id name "):
                self._name = line[8:].strip()[:100] or self._name
            elif line.startswith("option name "):
                name, _, spec = line[12:].partition(" type ")
                self._options[name.lower()] = spec
            elif line == "uciok":
                self._configure()
        elif self._state == "sync" and line == "readyok":
            self._timer.stop()
            self._state = "idle"
            self.ready.emit(self._name)
            self._dispatch()
        elif self._state == "barrier" and line == "readyok":
            if self._pending[0].chess960 != self._chess960:
                self._state = "idle"
                self._dispatch()
                return
            self._board, position, ms = self._pending
            self._pending = None
            self._state = "thinking"
            self._last_info = ""
            self._timer.start(ms + self.GRACE_MS)
            self._send(f"{position}\ngo movetime {ms}")
        elif self._state in ("thinking", "overtime", "discard"):
            if line.startswith("info ") and self._state != "discard":
                # Cerebrum rolls back an invalid position. Its next
                # bestmove may still look legal on the requested board.
                if line.startswith(("info string Invalid position", "info string Invalid move")):
                    self._fail(f"{self._name} が局面または棋譜を受け付けなかった")
                    return
                summary = _summary(line, self._board.turn)
                if summary and summary != self._last_info:
                    self._last_info = summary
                    self.info.emit(summary)
            elif line.split(maxsplit=1)[:1] == ["bestmove"]:
                discard = self._state == "discard"
                self._timer.stop()
                self._state = "idle"
                board, self._board = self._board, None
                if discard:
                    self._dispatch()
                    return
                try:
                    move = board.parse_uci(line.split()[1])
                    if not move:
                        raise ValueError
                except (IndexError, ValueError):
                    self._fail(f"{self._name} が非合法手を返した")
                    return
                self.move.emit(board.uci(move))
