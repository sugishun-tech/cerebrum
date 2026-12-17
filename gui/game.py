# SPDX-License-Identifier: GPL-3.0-or-later
"""A single editable main line, including arbitrary root FEN and history."""

import chess
import chess.pgn
from io import StringIO


def _check_board(board):
    if board.chess960 or type(board) is not chess.Board:
        raise ValueError("通常チェスの棋譜を指定")
    if not board.is_valid() or board.fullmove_number > 32767 or board.halfmove_clock > 255:
        raise ValueError("局面が不正か、手数が範囲外")


class _Mainline(chess.pgn.BaseVisitor):
    """Read the first main line directly into its board, without a PGN tree."""

    def begin_headers(self):
        self.headers = chess.pgn.Headers({})
        self.marker = None
        return self.headers

    def visit_header(self, tagname, tagvalue):
        self.headers[tagname] = tagvalue

    def begin_variation(self):
        return chess.pgn.SKIP

    def visit_board(self, board):
        # The engine receives the root FEN and all moves. A pawn move can
        # reset a bad halfmove count and hide an invalid root at the end.
        if not board.move_stack:
            _check_board(board)
        self.board = board

    def visit_move(self, board, move):
        if self.marker is not None or not move:
            raise ValueError("棋譜に不正な手がある")
        if len(board.move_stack) >= 2048:
            raise ValueError("棋譜が長すぎる")

    def visit_result(self, result):
        if self.marker is not None or self.headers.get("Result", "*") not in ("*", result):
            raise ValueError("棋譜の結果が一致しない")
        self.marker = result

    def result(self):
        if not self.board.move_stack and not any(k in self.headers for k in ("FEN", "Event")):
            raise ValueError("読み込める棋譜が見つからない")
        result = self.marker or self.headers.get("Result", "*")
        if result not in ("*", "1-0", "0-1", "1/2-1/2"):
            raise ValueError("棋譜の結果が不正")
        return self.board, result


class Game:
    def __init__(self, board=None):
        self.board = board if board is not None else chess.Board()
        self.future = []
        self.import_result = "*"
        self.line = []
        b = self.board.root()
        for move in self.board.move_stack:
            self._record(b, move)

    def _record(self, board, move):
        number, turn = board.fullmove_number, board.turn
        san = board.san_and_push(move)
        self.line.append((number, turn, san, len(self.line) + 1))

    def commit(self, move):
        if move not in self.board.legal_moves:
            raise ValueError("この局面では指せない手")
        self.import_result = "*"
        del self.line[self.index :]
        self._record(self.board, move)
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
        if len(text) > 1000000:
            raise ValueError("入力が長すぎる")
        text = text.strip().lstrip("\ufeff").strip()
        if not text:
            raise ValueError("有効な FEN または PGN を指定してほしい")
        result = "*"
        if text.split(maxsplit=1)[0].count("/") == 7:
            b = chess.Board(text)
        else:
            parsed = chess.pgn.read_game(StringIO(text), Visitor=_Mainline)
            if not parsed:
                raise ValueError("読み込める棋譜が見つからない")
            b, result = parsed
        _check_board(b)
        game = cls(b)
        game.import_result = result
        return game

    def outcome(self):
        b = self.board
        result = b.outcome()
        # A draw claim is optional in the source game. Keep a recorded
        # decision or a continuation even when local play would auto-claim.
        if result or self.future or self.import_result in ("1-0", "0-1"):
            return result
        if b.is_repetition(3):
            return chess.Outcome(chess.Termination.THREEFOLD_REPETITION, None)
        if b.is_fifty_moves():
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
