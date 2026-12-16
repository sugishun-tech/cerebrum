# SPDX-License-Identifier: GPL-3.0-or-later
"""A single editable main line, including arbitrary root FEN and history."""

import chess
import chess.pgn
from io import StringIO


class Game:
    def __init__(self, board=None):
        self.board = board if board is not None else chess.Board()
        self.future = []
        self.import_result = "*"
        self.line = []
        b = self.board.root()
        for move in self.board.move_stack:
            self.line.append((b.fullmove_number, b.turn, b.san(move), len(self.line) + 1))
            b.push(move)

    def commit(self, move):
        if move not in self.board.legal_moves:
            raise ValueError("この局面では指せない手")
        self.import_result = "*"
        del self.line[self.index :]
        self.line.append(
            (self.board.fullmove_number, self.board.turn, self.board.san(move), self.index + 1)
        )
        self.board.push(move)
        self.future.clear()

    def jump(self, index):
        if not 0 <= index <= self.length:
            raise ValueError("手数の範囲外")
        while index < self.index:
            self.future.append(self.board.pop())
        while index > self.index:
            self.board.push(self.future.pop())

    @property
    def index(self):
        return len(self.board.move_stack)

    @property
    def length(self):
        return self.index + len(self.future)

    def notation(self):
        return iter(self.line)

    @classmethod
    def parse(cls, text):
        text = text.strip()
        if not text or len(text) > 1000000:
            raise ValueError("有効な FEN または PGN を指定してほしい")
        p = None
        if "/" in text.split()[0]:
            b = chess.Board(text)
        else:
            p = chess.pgn.read_game(StringIO(text))
            if (
                not p
                or p.errors
                or (not p.next() and "FEN" not in p.headers and "[Event " not in text)
            ):
                raise ValueError("読み込める棋譜が見つからない")
            b = p.board()
            if b.chess960 or type(b) != chess.Board:
                raise ValueError("通常チェスの棋譜を指定")
            if not b.is_valid():
                raise ValueError("初期局面が不正")
            for m in p.mainline_moves():
                if len(b.move_stack) >= 2048:
                    raise ValueError("棋譜が長すぎる")
                if m not in b.legal_moves:
                    raise ValueError("棋譜に不正な手がある")
                b.push(m)
        if not b.is_valid() or b.fullmove_number > 32767 or b.halfmove_clock > 255:
            raise ValueError("局面が不正か、手数が範囲外")
        game = cls(b)
        if p and p.headers.get("Result") in {"1-0", "0-1", "1/2-1/2"}:
            game.import_result = p.headers["Result"]
        return game

    def outcome(self):
        b = self.board
        result = b.outcome()
        if not result and b.is_repetition(3):
            return chess.Outcome(chess.Termination.THREEFOLD_REPETITION, None)
        if not result and b.is_fifty_moves():
            return chess.Outcome(chess.Termination.FIFTY_MOVES, None)
        return result

    def pgn(self, white, black):
        p = chess.pgn.Game.from_board(self.board)
        p.headers.update({"Event": "Kifu Chess", "White": white, "Black": black})
        outcome = self.outcome()
        p.headers["Result"] = (
            outcome.result() if outcome else self.import_result if not self.future else "*"
        )
        return str(p) + "\n"
