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
    if board.ep_square is not None:
        if board.halfmove_clock:
            raise ValueError("アンパッサンと半手数が矛盾している")
        # Even without a legal capture, the EP target identifies the last
        # move. The moving pawn cannot have left a king in check beforehand.
        before = board.copy(stack=False)
        pawn = before.remove_piece_at(board.ep_square ^ 8)
        before.set_piece_at(board.ep_square ^ 24, pawn)
        if before.is_check():
            raise ValueError("ポーンを進める前に相手のキングが王手を受けている")


def _automatic_draw(board):
    # Only used when a legal move exists. Threefold and 50 moves are
    # claimable draws, not mandatory stops when editing a recorded game.
    return (board.halfmove_clock >= 150 or board.is_insufficient_material()
            or (board.halfmove_clock >= 16 and board.is_fivefold_repetition()))


class _Mainline(chess.pgn.BaseVisitor):
    """Read the first main line directly into its board, without a PGN tree."""

    def begin_headers(self):
        self.headers = chess.pgn.Headers({})
        self.marker = None
        self.in_variation = False
        return self.headers

    def visit_header(self, tagname, tagvalue):
        if tagname in ("Result", "SetUp", "FEN", "Variant") and (
            tagname in self.headers and self.headers[tagname] != tagvalue
        ):
            raise ValueError("棋譜のヘッダーが矛盾している")
        self.headers[tagname] = tagvalue

    def end_headers(self):
        setup = self.headers.get("SetUp")
        if setup == "1" and "FEN" not in self.headers:
            raise ValueError("開始局面の FEN がない")
        if setup not in (None, "0", "1") or (
            setup == "0" and self.headers.get("FEN", chess.STARTING_FEN) != chess.STARTING_FEN
        ):
            raise ValueError("開始局面の指定が不正")

    def begin_variation(self):
        self.in_variation = True
        return chess.pgn.SKIP

    def end_variation(self):
        self.in_variation = False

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
        # The parser can still find legal moves after an automatic draw.
        # A claimable draw, on the other hand, need not end a recorded game.
        if _automatic_draw(board):
            raise ValueError("自動引き分け成立後の手がある")

    def visit_result(self, result):
        if self.marker is not None or self.headers.get("Result", "*") not in ("*", result):
            raise ValueError("棋譜の結果が一致しない")
        self.marker = result

    def result(self):
        # An unclosed RAV makes the parser skip the rest of the main line.
        if self.in_variation:
            raise ValueError("変化手順の閉じ括弧がない")
        if not self.board.move_stack and not any(k in self.headers for k in ("FEN", "Event")):
            raise ValueError("読み込める棋譜が見つからない")
        result = self.marker or self.headers.get("Result", "*")
        if result not in ("*", "1-0", "0-1", "1/2-1/2"):
            raise ValueError("棋譜の結果が不正")
        if result != "*":
            outcome = self.board.outcome()
            if outcome and outcome.result() != result:
                raise ValueError("終局時の盤面と棋譜の結果が一致しない")
        roster = {key: self.headers[key] for key in ("Event", "Site", "Date", "Round", "White", "Black")
                  if key in self.headers}
        return self.board, result, roster


class Game:
    def __init__(self, board=None):
        self.board = board if board is not None else chess.Board()
        self.future = []
        self.import_result = "*"
        self.import_roster = {}
        self.line = []
        b = self.board.root()
        for move in self.board.move_stack:
            self._record(b, move)

    def _record(self, board, move):
        number, turn = board.fullmove_number, board.turn
        san = board.san_and_push(move)
        self.line.append((number, turn, san, len(self.line) + 1))

    def commit(self, move):
        if move not in self.board.legal_moves or _automatic_draw(self.board):
            raise ValueError("この局面では指せない手")
        self.import_result = "*"
        self.import_roster.clear()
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
        roster = {}
        if text[0] in "12345678pnbrqkPNBRQK" and text.split(maxsplit=1)[0].count("/") == 7:
            b = chess.Board(text)
        else:
            parsed = chess.pgn.read_game(StringIO(text, newline=None), Visitor=_Mainline)
            if not parsed:
                raise ValueError("読み込める棋譜が見つからない")
            b, result, roster = parsed
        _check_board(b)
        game = cls(b)
        game.import_result = result
        game.import_roster = roster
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

    def pgn(self, white, black, *, keep_roster=False):
        # The line already contains canonical SAN. Export just its visible
        # prefix, without rebuilding a tree or replaying all moves again.
        p = chess.pgn.Game()
        root = self.board.root()
        p.setup(root)
        if root.ep_square is not None:
            p.headers["FEN"] = root.fen(en_passant="fen")
        p.headers.update({"Event": "Kifu Chess", "White": white, "Black": black})
        if keep_roster:
            # Imported player names describe the moves even while reviewing
            # an earlier ply. A newly played branch clears the attribution.
            p.headers.update(self.import_roster)
        outcome = self.outcome()
        result = p.headers["Result"] = (
            outcome.result() if outcome else self.import_result if not self.future else "*"
        )
        exporter = chess.pgn.StringExporter(columns=None)
        exporter.begin_headers()
        for name, value in p.headers.items():
            exporter.visit_header(name, value)
        exporter.end_headers()
        tokens = []
        for number, turn, san, ply in self.line[:self.index]:
            if turn == chess.WHITE:
                tokens.append(f"{number}.")
            elif ply == 1:
                tokens.append(f"{number}...")
            tokens.append(san)
        tokens.append(result)
        exporter.write_token(" ".join(tokens))
        exporter.end_game()
        return exporter.result() + "\n"
