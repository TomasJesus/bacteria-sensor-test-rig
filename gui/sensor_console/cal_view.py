"""Calibration tab: the firmware's calibration grid, as it reports it.

Display only. Shows the "cal" summary (status letter per gain and duty, for each LED), fills in
"calpt" messages as they arrive (threshold per cell, blank and noise per channel for a clicked
cell) and marks the cell of the current settings. It does not compute or judge anything.
"""

import html

from PySide6.QtCore import Qt, Signal
from PySide6.QtGui import QBrush, QColor, QFont, QIcon, QPixmap
from PySide6.QtWidgets import (
    QAbstractItemView, QHBoxLayout, QHeaderView, QLabel, QPushButton, QSplitter, QTableWidget,
    QTableWidgetItem, QVBoxLayout, QWidget,
)

from .protocol import CAL_DUTIES, CAL_GAINS, CAL_STATUS, CALPT_COLUMNS, CALPT_STATUS_LETTER, CHANNELS, NUM_CH

LEDS = ("blue", "amber")


class CalibrationView(QWidget):
    request_table = Signal()  # the user wants the per-point values ("k")

    def __init__(self, parent=None):
        super().__init__(parent)
        self.gains: list[str] = list(CAL_GAINS)
        self.duties: list[int] = list(CAL_DUTIES)
        self.letters: dict[str, list[str]] = {}          # led -> one string per gain (summary)
        self.points: dict[tuple[str, str, int], dict] = {}  # (led, gain, duty) -> calpt message
        self.current: tuple[str, int, int] | None = None   # gain, blue duty, amber duty
        self.selected: tuple[str, str, int] | None = None

        lay = QVBoxLayout(self)
        lay.setContentsMargins(4, 4, 4, 4)

        top = QHBoxLayout()
        self.info = QLabel("No calibration received yet.")
        self.info.setWordWrap(True)
        self.info.setTextFormat(Qt.TextFormat.RichText)
        top.addWidget(self.info, 1)
        self.read_btn = QPushButton("Read table")
        self.read_btn.setToolTip("Ask the firmware for the values of every calibrated point (k, about 5 s)")
        self.read_btn.clicked.connect(self.request_table.emit)
        top.addWidget(self.read_btn)
        lay.addLayout(top)

        legend = " ".join(
            f"<span style='background:{bg}; color:{fg}'>&nbsp;{html.escape(name)}&nbsp;</span>"
            for name, bg, fg in CAL_STATUS.values())
        hint = QLabel(f"Rows: gain · columns: LED duty % · number: threshold of the F8 ratio, % rise · "
                      f"[ ]: current settings · {legend}")
        hint.setTextFormat(Qt.TextFormat.RichText)
        hint.setWordWrap(True)
        lay.addWidget(hint)

        split = QSplitter(Qt.Orientation.Horizontal)
        self.grids: dict[str, QTableWidget] = {}
        for led in LEDS:
            box = QWidget()
            bl = QVBoxLayout(box)
            bl.setContentsMargins(0, 0, 0, 0)
            title = QLabel(f"<b>{led.capitalize()} LED</b> (cell: threshold in %, "
                           f"{'chl_blue = F8/F3, other algae' if led == 'blue' else 'chl_amber = F8/F6, cyanobacteria'})")
            bl.addWidget(title)
            grid = QTableWidget(len(self.gains), len(self.duties))
            grid.setEditTriggers(QAbstractItemView.EditTrigger.NoEditTriggers)
            grid.setSelectionMode(QAbstractItemView.SelectionMode.SingleSelection)
            grid.verticalHeader().setDefaultSectionSize(18)
            grid.horizontalHeader().setSectionResizeMode(QHeaderView.ResizeMode.Stretch)
            grid.cellClicked.connect(lambda r, c, _led=led: self._on_cell(_led, r, c))
            bl.addWidget(grid)
            split.addWidget(box)
            self.grids[led] = grid

        details = QWidget()
        dl = QVBoxLayout(details)
        dl.setContentsMargins(0, 0, 0, 0)
        self.detail_title = QLabel("Click a cell for its values.")
        self.detail_title.setWordWrap(True)
        dl.addWidget(self.detail_title)
        self.detail = QTableWidget(NUM_CH, len(CALPT_COLUMNS))
        self.detail.setHorizontalHeaderLabels(list(CALPT_COLUMNS))
        for i, ch in enumerate(CHANNELS):
            pix = QPixmap(12, 12)
            pix.fill(QColor(ch.color))
            self.detail.setVerticalHeaderItem(i, QTableWidgetItem(QIcon(pix), f"{ch.name} {ch.label}"))
        self.detail.setEditTriggers(QAbstractItemView.EditTrigger.NoEditTriggers)
        self.detail.verticalHeader().setDefaultSectionSize(18)
        self.detail.horizontalHeader().setSectionResizeMode(QHeaderView.ResizeMode.Stretch)
        dl.addWidget(self.detail)
        split.addWidget(details)
        split.setSizes([400, 400, 260])
        lay.addWidget(split, 1)

        self._rebuild_headers()
        self._redraw()

    # ---- input from the window ----

    def clear(self) -> None:
        self.letters = {}
        self.points = {}
        self.selected = None
        self.info.setText("No calibration received yet.")
        self._show_detail()
        self._redraw()

    def clear_points(self) -> None:
        """A new calibration starts: forget the old grid."""
        self.letters = {}
        self.points = {}
        self._show_detail()
        self._redraw()

    def set_summary(self, msg: dict) -> None:
        gains, duties = msg.get("gains"), msg.get("duties")
        if isinstance(gains, list) and isinstance(duties, list) and gains and duties:
            if [str(g) for g in gains] != self.gains or list(duties) != self.duties:
                self.gains = [str(g) for g in gains]
                self.duties = [int(d) for d in duties if isinstance(d, int)]
                self._rebuild_headers()
        letters = {led: msg[led] for led in LEDS if isinstance(msg.get(led), list)}
        if letters:
            self.letters = letters

        ok = bool(msg.get("ok"))
        color = "#2e7d32" if ok else "#c62828"
        usable = msg.get("usable", {}) if isinstance(msg.get("usable"), dict) else {}
        src = "stored in the firmware" if msg.get("src") == "stored" else "just measured"
        self.info.setText(
            f"<b style='color:{color}'>{html.escape(str(msg.get('label', '')))}</b> · {src} · "
            f"usable points: blue {usable.get('blue', '?')}, amber {usable.get('amber', '?')} · "
            f"{msg.get('runs', '?')} runs per point · fs {msg.get('fs', '?')} · "
            f"saved: {'yes' if msg.get('saved') else 'no'}"
            + ("" if ok else " · <i>the previous calibration (if any) is still in use</i>"))
        self._redraw()

    def add_point(self, msg: dict) -> None:
        led, gain, duty = msg.get("led"), msg.get("gain"), msg.get("duty")
        if led not in LEDS or not isinstance(duty, int):
            return
        self.points[(led, str(gain), duty)] = msg
        self._redraw_cell(led, str(gain), duty)
        if self.selected == (led, str(gain), duty):
            self._show_detail()

    def set_current(self, gain: str | None, duty_blue: int | None, duty_amber: int | None) -> None:
        cur = None if gain is None else (gain, duty_blue, duty_amber)
        if cur != self.current:
            self.current = cur
            self._redraw()

    def has_points(self) -> bool:
        return bool(self.points)

    # ---- drawing ----

    def _rebuild_headers(self) -> None:
        for grid in self.grids.values():
            grid.setRowCount(len(self.gains))
            grid.setColumnCount(len(self.duties))
            grid.setVerticalHeaderLabels(self.gains)
            grid.setHorizontalHeaderLabels([f"{d}" for d in self.duties])

    def _letter(self, led: str, row: int, col: int) -> str:
        msg = self.points.get((led, self.gains[row], self.duties[col]))
        if msg is not None:  # a calpt is the newest information during a calibration
            return CALPT_STATUS_LETTER.get(str(msg.get("status")), "-")
        rows = self.letters.get(led)
        if rows and row < len(rows) and col < len(rows[row]):
            return rows[row][col]
        return "-"

    def _redraw(self) -> None:
        for led in LEDS:
            for r in range(len(self.gains)):
                for c in range(len(self.duties)):
                    self._draw(led, r, c)

    def _redraw_cell(self, led: str, gain: str, duty: int) -> None:
        if gain in self.gains and duty in self.duties:
            self._draw(led, self.gains.index(gain), self.duties.index(duty))

    def _draw(self, led: str, r: int, c: int) -> None:
        letter = self._letter(led, r, c)
        name, bg, fg = CAL_STATUS.get(letter, CAL_STATUS["-"])
        msg = self.points.get((led, self.gains[r], self.duties[c]))
        text = str(msg["min_pct"]) if msg is not None and "min_pct" in msg else ""
        item = QTableWidgetItem(text)
        item.setTextAlignment(Qt.AlignmentFlag.AlignCenter)
        item.setBackground(QBrush(QColor(bg)))
        item.setForeground(QBrush(QColor(fg)))
        item.setToolTip(f"{led} · gain {self.gains[r]} · duty {self.duties[c]} % · {name}"
                        + (f" · threshold {text} % rise" if text else ""))
        if self.current is not None:
            gain, db, da = self.current
            duty = db if led == "blue" else da
            if self.gains[r] == gain and self.duties[c] == duty:
                f = QFont(self.font())
                f.setBold(True)
                f.setUnderline(True)
                item.setFont(f)
                item.setText(f"[{text or name[:3]}]")
        self.grids[led].setItem(r, c, item)

    def _on_cell(self, led: str, row: int, col: int) -> None:
        self.selected = (led, self.gains[row], self.duties[col])
        self._show_detail()

    def _show_detail(self) -> None:
        if self.selected is None:
            self.detail_title.setText("Click a cell for its values.")
            self.detail.clearContents()
            return
        led, gain, duty = self.selected
        msg = self.points.get(self.selected)
        if msg is None:
            self.detail_title.setText(f"{led} · {gain} · {duty} %: no values here yet "
                                      "(press Read table, or not measured).")
            self.detail.clearContents()
            return
        min_txt = f" · threshold {msg['min_pct']} % rise" if "min_pct" in msg else ""
        self.detail_title.setText(f"{led} · {gain} · {duty} % · {msg.get('status', '?')}{min_txt}")
        for col, key in enumerate(CALPT_COLUMNS):
            values = msg.get(key)
            for row in range(NUM_CH):
                text = str(values[row]) if isinstance(values, list) and row < len(values) else ""
                item = QTableWidgetItem(text)
                item.setTextAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)
                self.detail.setItem(row, col, item)
