# SPDX-License-Identifier: GPL-3.0-or-later
"""Chessboard painting and intent only. Game state belongs to the window."""

from functools import lru_cache
import chess
import chess.svg
from PyQt5.QtCore import Qt, QPoint, QRectF, QSize, pyqtSignal
from PyQt5.QtGui import QBrush, QColor, QIcon, QPainter, QPen, QPixmap, QFont, QPainterPath
from PyQt5.QtSvg import QSvgRenderer
from PyQt5.QtWidgets import QApplication, QWidget

INK = "#192c34"
GREEN = "#126654"
LIGHT = "#f1ecd9"
DARK = "#669b89"


@lru_cache(maxsize=36)
def piece_art(symbol):
    svg = chess.svg.piece(chess.Piece.from_symbol(symbol))
    svg = svg.replace('"#000"', '"#19282e"').replace('"#fff"', '"#fffef9"')
    return QSvgRenderer(svg.encode())


@lru_cache(maxsize=128)
def sprite(symbol, span):
    p = QPixmap(span * 2, span * 2)
    p.fill(Qt.transparent)
    painter = QPainter(p)
    piece_art(symbol).render(painter, QRectF(0, 0, span * 2, span * 2))
    painter.end()
    p.setDevicePixelRatio(2)
    return p


def mark():
    p = QPixmap(128, 128)
    p.fill(Qt.transparent)
    q = QPainter(p)
    q.setRenderHint(QPainter.Antialiasing)
    q.setBrush(QColor(GREEN))
    q.setPen(Qt.NoPen)
    q.drawRoundedRect(QRectF(1, 1, 126, 126), 29, 29)
    piece_art("N").render(q, QRectF(4, 1, 119, 119))
    q.end()
    return QIcon(p)


class BoardView(QWidget):
    choose = pyqtSignal(int, int)

    def __init__(self):
        super().__init__()
        self.board = chess.Board()
        self.white_bottom = True
        self.enabled = True
        self.selected = self.grabbed = self.drag = self.press = None
        self.was_selected = False
        self.setMouseTracking(True)
        self.setFocusPolicy(Qt.StrongFocus)
        self.setAccessibleName("チェス盤")
        self.setMinimumSize(312, 312)

    def sizeHint(self):
        return QSize(560, 560)

    @property
    def unit(self):
        return min(self.width(), self.height()) // 8

    def origin(self):
        return QPoint((self.width() - 8 * self.unit) // 2, (self.height() - 8 * self.unit) // 2)

    def point(self, sq):
        col, row = chess.square_file(sq), chess.square_rank(sq)
        return self.origin() + QPoint(
            (col if self.white_bottom else 7 - col) * self.unit,
            (7 - row if self.white_bottom else row) * self.unit,
        )

    def locate(self, pt):
        rel = pt - self.origin()
        x, y = rel.x() // self.unit, rel.y() // self.unit
        if min(x, y) < 0 or max(x, y) > 7:
            return None
        return chess.square(x, 7 - y) if self.white_bottom else chess.square(7 - x, y)

    def reset(self):
        self.selected = self.grabbed = self.drag = self.press = None
        self.unsetCursor()
        self.update()

    def friendly(self, sq):
        return sq is not None and self.board.color_at(sq) == self.board.turn

    def mousePressEvent(self, event):
        if not self.enabled or event.button() != Qt.LeftButton:
            self.reset()
            return
        sq = self.locate(event.pos())
        if self.friendly(sq):
            self.was_selected = sq == self.selected
            self.selected = self.grabbed = sq
            self.press = event.pos()
            self.setCursor(Qt.ClosedHandCursor)
            self.update()
        elif self.selected is not None and sq is not None:
            self.try_move(sq)
        else:
            self.reset()

    def try_move(self, sq):
        src = self.selected
        moves = any(m.from_square == src and m.to_square == sq for m in self.board.legal_moves)
        self.reset()
        if moves:
            self.choose.emit(src, sq)

    def mouseReleaseEvent(self, event):
        if self.grabbed is None:
            return
        sq = self.locate(event.pos())
        if sq is not None and sq != self.grabbed:
            self.try_move(sq)
            return
        if sq is None or (self.was_selected and self.drag is None):
            self.selected = None
        self.drag = self.grabbed = self.press = None
        self.unsetCursor()
        self.update()

    def mouseMoveEvent(self, event):
        if not self.enabled:
            return
        if self.grabbed is not None:
            if (event.pos() - self.press).manhattanLength() >= QApplication.startDragDistance():
                self.drag = event.pos()
                self.update()
        else:
            self.setCursor(
                Qt.PointingHandCursor
                if self.friendly(self.locate(event.pos())) or self.selected is not None
                else Qt.ArrowCursor
            )

    def keyPressEvent(self, event):
        if event.key() == Qt.Key_Escape:
            self.reset()
        else:
            super().keyPressEvent(event)

    def paintEvent(self, event):
        p = QPainter(self)
        p.setRenderHints(QPainter.Antialiasing | QPainter.SmoothPixmapTransform)
        u = self.unit
        b = self.board
        clip = QPainterPath()
        clip.addRoundedRect(QRectF(self.origin().x(), self.origin().y(), 8 * u, 8 * u), 7, 7)
        p.setClipPath(clip)
        f = QFont("DejaVu Sans")
        f.setBold(True)
        f.setPixelSize(max(10, min(14, u // 5)))
        p.setFont(f)
        last = b.peek() if b.move_stack else None
        targets = (
            {m.to_square for m in b.legal_moves if m.from_square == self.selected}
            if self.selected is not None
            else set()
        )
        checked = b.king(b.turn) if b.is_check() else None
        for s in chess.SQUARES:
            a = self.point(s)
            x, y = a.x(), a.y()
            dark = not (chess.square_file(s) + chess.square_rank(s)) % 2
            bg = DARK if dark else LIGHT
            if last and s in (last.from_square, last.to_square):
                bg = "#b2ca63" if dark else "#f3e885"
            if s == self.selected:
                bg = "#f8d160"
            if s == checked:
                bg = "#ea8672"
            p.fillRect(x, y, u, u, QColor(bg))
            p.setPen(QColor("#fffdf0" if dark and bg == DARK else "#385c51"))
            if x == self.origin().x():
                p.drawText(
                    x + 3,
                    y + 1,
                    u - 4,
                    u - 2,
                    Qt.AlignLeft | Qt.AlignTop,
                    chess.square_name(s)[1],
                )
            if y == self.origin().y() + u * 7:
                p.drawText(
                    x + 1,
                    y,
                    u - 4,
                    u - 1,
                    Qt.AlignRight | Qt.AlignBottom,
                    chess.square_name(s)[0],
                )
            piece = b.piece_at(s)
            if piece and not (self.drag is not None and s == self.grabbed):
                size = round(u * 0.87)
                p.drawPixmap(
                    x + (u - size) // 2, y + (u - size) // 2, sprite(piece.symbol(), size)
                )
            if s in targets:
                p.setBrush(Qt.NoBrush)
                if piece:
                    p.setPen(QPen(QColor(19, 71, 59, 145), max(3, u // 14)))
                    p.drawEllipse(QRectF(x + u * 0.07, y + u * 0.07, u * 0.86, u * 0.86))
                else:
                    p.setPen(Qt.NoPen)
                    p.setBrush(QColor(19, 71, 59, 117))
                    p.drawEllipse(QRectF(x + u * 0.35, y + u * 0.35, u * 0.3, u * 0.3))
        if self.drag is not None and b.piece_at(self.grabbed):
            p.drawPixmap(
                self.drag - QPoint(u // 2, u // 2), sprite(b.piece_at(self.grabbed).symbol(), u)
            )
        p.end()
