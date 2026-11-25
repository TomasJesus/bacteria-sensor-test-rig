"""One bar per AS7341 channel, drawn in the colour of its wavelength.

Display only: bar height is value / top, where top = fs / scale divisor (or a log version of
it). Values above the top are drawn full height with a white arrow (clipped). Saturation never
changes a bar's colour; a saturated bar gets a white outline, a SAT badge and a bold value.
"""

import math

from PySide6.QtCore import QPointF, QRectF, Qt
from PySide6.QtGui import QColor, QFont, QPainter, QPen, QPolygonF
from PySide6.QtWidgets import QSizePolicy, QWidget

from .protocol import CHANNELS, NUM_CH, SEPARATE_ORDER, SPECTRUM_ORDER

BACKGROUND = QColor("#16181c")  # fixed dark panel, whatever the system theme
GRID = QColor(255, 255, 255, 28)
TEXT = QColor("#e8eaed")
TEXT_DIM = QColor("#9aa0a6")
SAT_OUTLINE = QColor("#ffffff")

BADGE_H = 18
ARROW_H = 9      # clip arrow above a bar that goes past the top of the scale
LABEL_H = 52
AXIS_W = 46      # room for the scale labels on the left
GAP_SLOTS = 0.7  # space between the spectrum and the Clear bar, in bar slots
STALE_OPACITY = 0.4


class ChannelBars(QWidget):
    def __init__(self, parent=None):
        super().__init__(parent)
        self.setMinimumHeight(240)
        self.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Expanding)
        self._ch: list[int] | None = None
        self._sat: list[int] = [0] * NUM_CH
        self._fs = 1
        self._log = False
        self._stale = False
        self._divisor = 4  # top of the scale = fs / divisor

    # ---- public ----

    def set_reading(self, ch: list[int], sat: list[int], fs: int) -> None:
        if len(ch) != NUM_CH:
            return
        self._ch = [int(v) for v in ch]
        self._sat = [int(v) for v in sat] if len(sat) == NUM_CH else [0] * NUM_CH
        self._fs = max(1, int(fs))
        self.update()

    def clear(self) -> None:
        self._ch = None
        self._sat = [0] * NUM_CH
        self.update()

    def set_log_scale(self, on: bool) -> None:
        self._log = on
        self.update()

    def set_scale_divisor(self, divisor: int) -> None:
        """Top of the bars = fs / divisor (1 = full scale). Display only."""
        self._divisor = max(1, int(divisor))
        self.update()

    def top_value(self) -> int:
        return max(1, self._fs // self._divisor)

    def set_stale(self, stale: bool) -> None:
        if stale != self._stale:
            self._stale = stale
            self.update()

    # ---- drawing ----

    def _fraction(self, value: int) -> float:
        value = max(0, value)
        top = self.top_value()
        if self._log:
            return min(1.0, math.log1p(value) / math.log1p(top))
        return min(1.0, value / top)

    def paintEvent(self, _event) -> None:
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing)
        p.fillRect(self.rect(), BACKGROUND)

        margin = 12
        left, right = margin + AXIS_W, self.width() - margin
        top = margin + BADGE_H + ARROW_H + 6
        bottom = self.height() - margin - LABEL_H
        plot_h = max(10, bottom - top)

        n_slots = len(SPECTRUM_ORDER) + len(SEPARATE_ORDER) + GAP_SLOTS
        slot_w = (right - left) / n_slots
        bar_w = slot_w * 0.62

        self._draw_grid(p, left, right, top, plot_h)

        slots = [(idx, i) for i, idx in enumerate(SPECTRUM_ORDER)]
        slots += [(idx, len(SPECTRUM_ORDER) + GAP_SLOTS + i) for i, idx in enumerate(SEPARATE_ORDER)]

        # Divider before Clear.
        x_div = left + (len(SPECTRUM_ORDER) + GAP_SLOTS / 2) * slot_w
        p.setPen(QPen(GRID, 1, Qt.PenStyle.DashLine))
        p.drawLine(int(x_div), int(top - BADGE_H), int(x_div), int(bottom + LABEL_H))

        for ch_index, slot in slots:
            cx = left + (slot + 0.5) * slot_w
            self._draw_bar(p, ch_index, cx, bar_w, top, bottom, plot_h, slot_w)
        p.end()

    def _draw_grid(self, p: QPainter, left: float, right: float, top: float, plot_h: float) -> None:
        small = QFont(self.font())
        small.setPointSizeF(max(7.0, small.pointSizeF() - 1.5))
        p.setFont(small)
        top_value = self.top_value()
        top_label = "fs" if self._divisor == 1 else f"fs/{self._divisor}"
        if self._log:
            ticks = ((0.25, ""), (0.5, ""), (0.75, ""), (1.0, top_label))
        else:
            ticks = ((0.25, ""), (0.5, str(top_value // 2)), (0.75, ""), (1.0, top_label))
        for frac, label in ticks:
            y = top + plot_h * (1 - frac)
            p.setPen(QPen(GRID, 1))
            p.drawLine(int(left), int(y), int(right), int(y))
            if label:
                p.setPen(TEXT_DIM)
                p.drawText(QRectF(4, y - 8, left - 8, 16), Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter, label)
        if self._log:
            p.setPen(TEXT_DIM)
            p.drawText(QRectF(4, top + plot_h - 16, left - 8, 16), Qt.AlignmentFlag.AlignRight, "log")

    def _draw_bar(self, p: QPainter, i: int, cx: float, bar_w: float, top: float,
                  bottom: float, plot_h: float, slot_w: float) -> None:
        channel = CHANNELS[i]
        color = QColor(channel.color)
        sat = self._ch is not None and self._sat[i] == 1

        if self._ch is not None:
            h = plot_h * self._fraction(self._ch[i])
            rect = QRectF(cx - bar_w / 2, bottom - h, bar_w, h)
            p.setOpacity(STALE_OPACITY if self._stale else 1.0)
            p.fillRect(rect, color)
            if sat:
                p.setPen(QPen(SAT_OUTLINE, 2.5))
                p.setBrush(Qt.BrushStyle.NoBrush)
                p.drawRect(rect.adjusted(-1.5, -1.5, 1.5, 1.5))
            else:
                # Thin lighter edge so dark colours (violet, NIR) stay visible on the dark panel.
                p.setPen(QPen(color.lighter(160), 1))
                p.setBrush(Qt.BrushStyle.NoBrush)
                p.drawRect(rect)
            p.setOpacity(1.0)

            clipped = self._ch[i] > self.top_value()
            if clipped:
                self._draw_clip_arrow(p, cx, top - 3)
            if sat:
                self._draw_badge(p, cx, bottom - h - (ARROW_H + 6 if clipped else 4))

        # Labels under the bar: name, wavelength, value.
        bold = QFont(self.font())
        bold.setBold(True)
        normal = QFont(self.font())
        small = QFont(self.font())
        small.setPointSizeF(max(7.0, small.pointSizeF() - 1))
        box_w = slot_w

        p.setPen(TEXT)
        p.setFont(bold)
        p.drawText(QRectF(cx - box_w / 2, bottom + 4, box_w, 16), Qt.AlignmentFlag.AlignHCenter, channel.name)
        p.setPen(TEXT_DIM)
        p.setFont(small)
        p.drawText(QRectF(cx - box_w / 2, bottom + 19, box_w, 14), Qt.AlignmentFlag.AlignHCenter, channel.label)
        p.setPen(TEXT)
        p.setFont(bold if sat else normal)
        value = "—" if self._ch is None else str(self._ch[i])
        p.drawText(QRectF(cx - box_w / 2, bottom + 33, box_w, 16), Qt.AlignmentFlag.AlignHCenter, value)

    def _draw_clip_arrow(self, p: QPainter, cx: float, y_bottom: float) -> None:
        """Small white arrow: the value is above the top of the scale (not saturation)."""
        w = 12
        arrow = QPolygonF([QPointF(cx - w / 2, y_bottom), QPointF(cx + w / 2, y_bottom),
                           QPointF(cx, y_bottom - ARROW_H)])
        p.setPen(QPen(BACKGROUND, 1))
        p.setBrush(SAT_OUTLINE)
        p.drawPolygon(arrow)

    def _draw_badge(self, p: QPainter, cx: float, y_bottom: float) -> None:
        font = QFont(self.font())
        font.setBold(True)
        font.setPointSizeF(max(7.0, font.pointSizeF() - 1.5))
        p.setFont(font)
        w = 34
        y = max(2.0, y_bottom - BADGE_H)
        rect = QRectF(cx - w / 2, y, w, BADGE_H - 2)
        p.setPen(Qt.PenStyle.NoPen)
        p.setBrush(SAT_OUTLINE)
        p.drawRoundedRect(rect, 4, 4)
        p.setPen(QColor("#111111"))
        p.drawText(rect, Qt.AlignmentFlag.AlignCenter, "SAT")
