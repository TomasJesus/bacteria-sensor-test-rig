"""Main window of the bench test console (layout: docs/PLAN.md section 6).

Display and control only. Every button state comes from the latest "state" message, never
from what the GUI sent. Nothing here computes, filters or judges sensor data.
"""

import html
import json
import time

from PySide6.QtCore import Qt, QTimer, QUrl
from PySide6.QtGui import QCloseEvent, QColor, QDesktopServices, QFont, QIcon, QPixmap
from PySide6.QtWidgets import (
    QAbstractItemView, QButtonGroup, QCheckBox, QComboBox, QGridLayout, QGroupBox, QHBoxLayout,
    QHeaderView, QLabel, QLineEdit, QMainWindow, QMessageBox, QPlainTextEdit, QProgressBar,
    QPushButton, QSlider, QTableWidget, QTableWidgetItem, QTabWidget, QToolButton, QVBoxLayout,
    QWidget,
)

from .cal_view import CalibrationView
from .channel_bars import ChannelBars
from .fake_device import FakeDevice
from .link import DeviceLink
from .protocol import (
    CHANNELS, DETECT_COLORS, HELLO_TIMEOUT_S, NUM_CH, PROTO_VERSION, SAMPLE_LABELS, STALE_COLORS,
    STREAM_STALE_S, T_CAL, T_CALPT, T_DETECT, T_ERROR, T_HELLO, T_READING, T_STATE, T_TEST,
    TEST_COLUMNS, VOTE_NAMES, Cmd,
)
from .serial_link import SerialLink, available_ports
from .session_log import SessionLog

BLUE_COLOR = "#1565c0"
AMBER_COLOR = "#ff8f00"
LOG_MAX_LINES = 3000

# Bar scale choices: (label, divisor). Top of the bars = fs / divisor. Display only.
BAR_SCALES = (("fs", 1), ("fs/2", 2), ("fs/4", 4), ("fs/8", 8))
DEFAULT_BAR_SCALE = 2  # index into BAR_SCALES: fs/4


def _checked_style(color: str, text: str = "#ffffff") -> str:
    return f"QPushButton:checked {{ background-color: {color}; color: {text}; font-weight: bold; }}"


class MainWindow(QMainWindow):
    def __init__(self, start_fake: bool = False, port: str | None = None, log_dir: str | None = None):
        super().__init__()
        self.session = SessionLog(log_dir)  # log_YYMMDD_hhmmss.txt, opened now
        self.label_set_t: float | None = None  # PC time the sample label was last set
        self.setWindowTitle("Bacteria sensor test console")
        self.resize(1100, 760)

        self.link: DeviceLink | None = None
        self.state: dict | None = None
        self.hello: dict | None = None
        self.ready = False            # hello received (or the 3 s fallback passed)
        self.last_msg_t: float | None = None
        self.last_reading_t: float | None = None
        self.last_detect_t: float | None = None
        self.last_detect: dict | None = None
        self.last_seq: int | None = None
        self.lost = 0
        self.last_cal: dict | None = None
        self.cal_started_t: float | None = None  # PC time of the first calibration run
        self.cal_table_asked = False              # "k" sent once this session
        self.cal_box: QMessageBox | None = None
        self._updating = False        # True while widgets are set from a state message

        self._build_ui()
        self._refresh_ports(select=port)

        self._status_timer = QTimer(self)
        self._status_timer.setInterval(250)
        self._status_timer.timeout.connect(self._on_status_timer)
        self._status_timer.start()

        self._update_enabled()
        self._update_status()

        if self.session.ok:
            self.session.write("INFO", "console started" + (" with --fake" if start_fake else ""))
            self._log(f"● saving the session log to {self.session.path}", "#2e7d32")
        else:
            self._log(f"⚠ could not create the session log in {self.session.folder}: {self.session.error}",
                      "#c62828")
        self._update_log_label()

        if start_fake:
            self.fake_check.setChecked(True)
            QTimer.singleShot(0, self._connect)

    # ================================================================== UI

    def _build_ui(self) -> None:
        central = QWidget()
        root = QVBoxLayout(central)
        root.setSpacing(8)
        self.setCentralWidget(central)

        # ---- connection bar ----
        bar = QHBoxLayout()
        bar.addWidget(QLabel("Port"))
        self.port_combo = QComboBox()
        self.port_combo.setMinimumWidth(280)
        bar.addWidget(self.port_combo)
        self.refresh_btn = QToolButton()
        self.refresh_btn.setText("Refresh")
        self.refresh_btn.setToolTip("Rescan serial ports")
        self.refresh_btn.clicked.connect(lambda: self._refresh_ports())
        bar.addWidget(self.refresh_btn)
        self.connect_btn = QPushButton("Connect")
        self.connect_btn.clicked.connect(self._on_connect_clicked)
        bar.addWidget(self.connect_btn)
        self.fake_check = QCheckBox("Fake device")
        self.fake_check.toggled.connect(self._update_enabled)
        bar.addWidget(self.fake_check)
        bar.addStretch(1)
        root.addLayout(bar)

        self.status_label = QLabel()
        self.status_label.setTextFormat(Qt.TextFormat.RichText)
        root.addWidget(self.status_label)

        # ---- control groups ----
        groups = QHBoxLayout()
        groups.addWidget(self._build_led_group(), 3)
        groups.addWidget(self._build_sensor_group(), 3)
        groups.addWidget(self._build_test_group(), 4)
        root.addLayout(groups)
        root.addWidget(self._build_sample_group())

        # ---- channel bars ----
        header = QHBoxLayout()
        title = QLabel("Channels")
        f = title.font()
        f.setBold(True)
        title.setFont(f)
        header.addWidget(title)
        self.reading_info = QLabel("no reading yet")
        header.addWidget(self.reading_info, 1)
        header.addWidget(QLabel("Top of bars"))
        self.scale_combo = QComboBox()
        for label, divisor in BAR_SCALES:
            self.scale_combo.addItem(label, divisor)
        self.scale_combo.setToolTip("Value at the top of the bars. Higher values are clipped (white arrow). "
                                    "Display only.")
        header.addWidget(self.scale_combo)
        self.log_scale_check = QCheckBox("Log scale")
        header.addWidget(self.log_scale_check)
        root.addLayout(header)

        self.bars = ChannelBars()
        self.log_scale_check.toggled.connect(self.bars.set_log_scale)
        self.scale_combo.currentIndexChanged.connect(
            lambda _i: self.bars.set_scale_divisor(self.scale_combo.currentData()))
        self.scale_combo.setCurrentIndex(DEFAULT_BAR_SCALE)
        self.bars.set_scale_divisor(self.scale_combo.currentData())
        root.addWidget(self.bars, 3)

        # ---- detection banner ----
        self.banner = QLabel()
        self.banner.setTextFormat(Qt.TextFormat.RichText)
        self.banner.setMinimumHeight(46)
        self.banner.setWordWrap(True)
        root.addWidget(self.banner)
        self._show_banner(None, stale=False)

        # ---- bottom tabs ----
        self.tabs = QTabWidget()
        self.tabs.addTab(self._build_log_tab(), "Log")
        self.tabs.addTab(self._build_test_tab(), "Last test")
        self.tabs.addTab(self._build_cal_tab(), "Calibration")
        root.addWidget(self.tabs, 2)

    def _build_led_group(self) -> QGroupBox:
        g = QGroupBox("LEDs")
        lay = QGridLayout(g)

        self.blue_btn = QPushButton("Blue")
        self.amber_btn = QPushButton("Amber")
        self.off_btn = QPushButton("Off")
        self.cycle_btn = QPushButton("Cycle")
        for btn in (self.blue_btn, self.amber_btn, self.off_btn, self.cycle_btn):
            btn.setCheckable(True)
        self.blue_btn.setStyleSheet(_checked_style(BLUE_COLOR))
        self.amber_btn.setStyleSheet(_checked_style(AMBER_COLOR, "#202020"))
        self.off_btn.setStyleSheet(_checked_style("#424242"))
        self.cycle_btn.setStyleSheet(_checked_style("#6a1b9a"))
        self.blue_btn.clicked.connect(lambda: self._cmd(Cmd.BLUE))
        self.amber_btn.clicked.connect(lambda: self._cmd(Cmd.AMBER))
        self.off_btn.clicked.connect(lambda: self._cmd(Cmd.OFF))
        self.cycle_btn.clicked.connect(lambda: self._cmd(Cmd.CYCLE))
        lay.addWidget(self.blue_btn, 0, 0)
        lay.addWidget(self.amber_btn, 0, 1)
        lay.addWidget(self.off_btn, 0, 2)
        lay.addWidget(self.cycle_btn, 1, 0)

        self.blue_slider, self.blue_value = self._make_duty_slider(lay, 2, "Blue", Cmd.duty_blue)
        self.amber_slider, self.amber_value = self._make_duty_slider(lay, 3, "Amber", Cmd.duty_amber)
        return g

    def _make_duty_slider(self, lay: QGridLayout, row: int, name: str, make_cmd):
        lay.addWidget(QLabel(name), row, 0)
        slider = QSlider(Qt.Orientation.Horizontal)
        slider.setRange(0, 100)
        slider.setSingleStep(5)
        slider.setPageStep(10)
        value = QLabel("–")
        value.setMinimumWidth(40)
        value.setAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)

        def on_value(v: int) -> None:
            value.setText(f"{v} %")
            # Keyboard / click on the track: send now. While dragging: wait for release.
            if not self._updating and not slider.isSliderDown():
                self._cmd(make_cmd(v))

        slider.valueChanged.connect(on_value)
        slider.sliderReleased.connect(lambda: self._cmd(make_cmd(slider.value())))
        lay.addWidget(slider, row, 1)
        lay.addWidget(value, row, 2)
        return slider, value

    def _build_sensor_group(self) -> QGroupBox:
        g = QGroupBox("Sensor")
        lay = QGridLayout(g)
        self.read_btn = QPushButton("Read once")
        self.read_btn.clicked.connect(lambda: self._cmd(Cmd.READ))
        self.stream_btn = QPushButton("Stream")
        self.stream_btn.setCheckable(True)
        self.stream_btn.setStyleSheet(_checked_style("#2e7d32"))
        self.stream_btn.clicked.connect(lambda: self._cmd(Cmd.STREAM))
        lay.addWidget(self.read_btn, 0, 0, 1, 2)
        lay.addWidget(self.stream_btn, 0, 2, 1, 2)

        lay.addWidget(QLabel("Gain"), 1, 0)
        self.gain_down_btn = QPushButton("−")
        self.gain_down_btn.setFixedWidth(32)
        self.gain_down_btn.clicked.connect(lambda: self._cmd(Cmd.GAIN_DOWN))
        self.gain_label = QLabel("–")
        self.gain_label.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self.gain_label.setMinimumWidth(50)
        self.gain_up_btn = QPushButton("+")
        self.gain_up_btn.setFixedWidth(32)
        self.gain_up_btn.clicked.connect(lambda: self._cmd(Cmd.GAIN_UP))
        lay.addWidget(self.gain_down_btn, 1, 1)
        lay.addWidget(self.gain_label, 1, 2)
        lay.addWidget(self.gain_up_btn, 1, 3)

        self.scan_btn = QPushButton("I2C scan")
        self.scan_btn.clicked.connect(lambda: self._cmd(Cmd.I2C_SCAN))
        lay.addWidget(self.scan_btn, 2, 0, 1, 2)
        self.sensor_label = QLabel("sensor: –")
        lay.addWidget(self.sensor_label, 3, 0, 1, 4)
        return g

    def _build_test_group(self) -> QGroupBox:
        g = QGroupBox("Test && detection")
        lay = QGridLayout(g)
        self.test_btn = QPushButton("Run test")
        self.test_btn.clicked.connect(lambda: self._cmd(Cmd.TEST))
        self.auto_btn = QPushButton("Auto test")
        self.auto_btn.setCheckable(True)
        self.auto_btn.setStyleSheet(_checked_style("#2e7d32"))
        self.auto_btn.clicked.connect(lambda: self._cmd(Cmd.AUTO_TEST))
        self.abort_btn = QPushButton("Abort")
        self.abort_btn.clicked.connect(lambda: self._cmd(Cmd.ABORT))
        lay.addWidget(self.test_btn, 0, 0)
        lay.addWidget(self.auto_btn, 0, 1)
        lay.addWidget(self.abort_btn, 0, 2)

        self.calibrate_btn = QPushButton("Calibrate…")
        self.calibrate_btn.setToolTip("Clean water in the box: the firmware runs several test sequences, "
                                      "checks them and saves the calibration")
        self.calibrate_btn.clicked.connect(self._on_calibrate)
        self.clear_cal_btn = QPushButton("Clear calibration")
        self.clear_cal_btn.clicked.connect(self._on_clear_cal)
        lay.addWidget(self.calibrate_btn, 1, 0)
        lay.addWidget(self.clear_cal_btn, 1, 1)

        self.cal_label = QLabel("calibration: –")
        self.cal_label.setTextFormat(Qt.TextFormat.RichText)
        lay.addWidget(self.cal_label, 2, 0, 1, 3)
        self.busy_label = QLabel("busy: –")
        lay.addWidget(self.busy_label, 3, 0, 1, 3)

        self.cal_bar = QProgressBar()
        self.cal_bar.setRange(0, 100)
        self.cal_bar.setTextVisible(True)
        self.cal_bar.setVisible(False)
        lay.addWidget(self.cal_bar, 4, 0, 1, 3)
        return g

    def _build_sample_group(self) -> QGroupBox:
        """What is in the box, as the user says. Only written to the session log."""
        g = QGroupBox("Sample in the box (for the log file)")
        lay = QHBoxLayout(g)
        self.label_group = QButtonGroup(self)
        self.label_group.setExclusive(True)
        self.label_buttons: dict[str, QPushButton] = {}
        for key, text in SAMPLE_LABELS:
            btn = QPushButton(text)
            btn.setCheckable(True)
            btn.setStyleSheet(_checked_style("#37474f"))
            btn.setToolTip(f"Mark everything from now on as '{key}' in the log file")
            btn.clicked.connect(lambda _checked=False, k=key: self._on_label(k))
            self.label_group.addButton(btn)
            self.label_buttons[key] = btn
            lay.addWidget(btn)
        self.label_info = QLabel("no sample label yet")
        self.label_info.setToolTip("Fluorescence depends on the cells' recent light history: keep the lid "
                                   "closed a few minutes after putting a sample in, before testing.")
        lay.addWidget(self.label_info, 1)
        self.note_edit = QLineEdit()
        self.note_edit.setPlaceholderText("note for the log, e.g. fresh water, stirred")
        self.note_edit.setMaximumWidth(280)
        self.note_edit.returnPressed.connect(self._on_note)
        lay.addWidget(self.note_edit)
        note_btn = QPushButton("Add note")
        note_btn.clicked.connect(self._on_note)
        lay.addWidget(note_btn)
        return g

    def _on_label(self, key: str) -> None:
        if key == self.session.label:
            return
        self.session.set_label(key)
        self.label_set_t = time.monotonic()
        text = dict(SAMPLE_LABELS).get(key, key)
        self._log(f"● sample label: {text}", "#37474f")
        self._update_label_info()

    def _update_label_info(self) -> None:
        if self.label_set_t is None:
            self.label_info.setText("no sample label yet: pick what is in the box")
            return
        mins = int((time.monotonic() - self.label_set_t) // 60)
        self.label_info.setText(f"set {mins} min ago · wait a few minutes with the lid closed after "
                                "changing the sample")

    def _on_note(self) -> None:
        text = self.note_edit.text().strip()
        if text:
            self.session.write("NOTE", text)
            self._log(f"● note: {text}", "#37474f")
            self.note_edit.clear()

    def _build_log_tab(self) -> QWidget:
        w = QWidget()
        lay = QVBoxLayout(w)
        lay.setContentsMargins(4, 4, 4, 4)
        self.log_view = QPlainTextEdit()
        self.log_view.setReadOnly(True)
        self.log_view.setMaximumBlockCount(LOG_MAX_LINES)
        mono = QFont("Consolas")
        mono.setStyleHint(QFont.StyleHint.Monospace)
        self.log_view.setFont(mono)
        lay.addWidget(self.log_view)

        row = QHBoxLayout()
        self.show_json_check = QCheckBox("Show all JSON")
        self.show_json_check.setToolTip("Also log every reading and state message here "
                                        "(the log file always has everything)")
        row.addWidget(self.show_json_check)
        self.log_file_label = QLabel()
        row.addWidget(self.log_file_label, 1)
        self.open_logs_btn = QPushButton("Open log folder")
        self.open_logs_btn.clicked.connect(
            lambda: QDesktopServices.openUrl(QUrl.fromLocalFile(str(self.session.folder))))
        row.addWidget(self.open_logs_btn)
        row.addWidget(QLabel("send:"))
        self.send_edit = QLineEdit()
        self.send_edit.setPlaceholderText("command, e.g. pb60")
        self.send_edit.setMaximumWidth(260)
        self.send_edit.returnPressed.connect(self._on_send_clicked)
        row.addWidget(self.send_edit)
        self.send_btn = QPushButton("Send")
        self.send_btn.clicked.connect(self._on_send_clicked)
        row.addWidget(self.send_btn)
        lay.addLayout(row)
        return w

    def _build_test_tab(self) -> QWidget:
        w = QWidget()
        lay = QVBoxLayout(w)
        lay.setContentsMargins(4, 4, 4, 4)
        self.test_info = QLabel("No test result yet.")
        lay.addWidget(self.test_info)
        self.test_table = QTableWidget(NUM_CH, len(TEST_COLUMNS))
        self.test_table.setHorizontalHeaderLabels(list(TEST_COLUMNS))
        for i, ch in enumerate(CHANNELS):
            pix = QPixmap(12, 12)
            pix.fill(QColor(ch.color))
            item = QTableWidgetItem(QIcon(pix), f"{ch.name} {ch.label}")
            self.test_table.setVerticalHeaderItem(i, item)
        self.test_table.setEditTriggers(QAbstractItemView.EditTrigger.NoEditTriggers)
        self.test_table.verticalHeader().setDefaultSectionSize(20)  # fit more rows
        self.test_table.horizontalHeader().setSectionResizeMode(QHeaderView.ResizeMode.Stretch)
        lay.addWidget(self.test_table)
        return w

    def _build_cal_tab(self) -> QWidget:
        self.cal_view = CalibrationView()
        self.cal_view.request_table.connect(self._request_cal_table)
        return self.cal_view

    # ================================================================== connection

    def _refresh_ports(self, select: str | None = None) -> None:
        current = select or self.port_combo.currentData()
        self.port_combo.clear()
        ports = available_ports()
        for device, desc in ports:
            label = desc if device in desc else f"{device} · {desc}"
            self.port_combo.addItem(label, device)
        if not ports:
            self.port_combo.addItem("(no serial ports found)", None)
        if current is not None:
            i = self.port_combo.findData(current)
            if i >= 0:
                self.port_combo.setCurrentIndex(i)

    def _on_connect_clicked(self) -> None:
        if self.link is not None and self.link.is_open():
            self.link.close()
        else:
            self._connect()

    def _connect(self) -> None:
        if self.link is not None and self.link.is_open():
            return
        if self.fake_check.isChecked():
            link: DeviceLink = FakeDevice()
        else:
            port = self.port_combo.currentData()
            if port is None:
                QMessageBox.warning(self, "No port", "No serial port selected. Plug in the board and press Refresh.")
                return
            link = SerialLink(port)

        self.link = link
        # The session log gets every line first, exactly as received.
        link.message.connect(lambda _msg, raw: self.session.write("RX", raw))
        link.text_line.connect(lambda line: self.session.write("RX", line))
        link.warning.connect(lambda w: self.session.write("WARN", w))
        link.opened.connect(self._on_opened)
        link.closed.connect(self._on_closed)
        link.text_line.connect(self._on_text_line)
        link.message.connect(self._on_message)
        link.warning.connect(lambda w: self._log(f"⚠ {w}", "#e65100"))
        self._reset_session()
        link.open()

    def _reset_session(self) -> None:
        self.state = None
        self.hello = None
        self.ready = False
        self.last_msg_t = None
        self.last_reading_t = None
        self.last_detect_t = None
        self.last_detect = None
        self.last_seq = None
        self.lost = 0
        self.last_cal = None
        self.cal_started_t = None
        self.cal_table_asked = False
        self.cal_view.clear()
        self.cal_bar.setVisible(False)
        self.bars.clear()
        self.bars.set_stale(False)
        self.reading_info.setText("no reading yet")
        self._show_banner(None, stale=False)

    def _on_opened(self, desc: str) -> None:
        self.session.write("INFO", f"connected to {desc}")
        self._log(f"● opened {desc}, waiting for hello", "#2e7d32")
        link = self.link
        QTimer.singleShot(int(HELLO_TIMEOUT_S * 1000), lambda: self._hello_fallback(link))
        self._update_enabled()
        self._update_status()

    def _hello_fallback(self, link: DeviceLink | None) -> None:
        if link is not self.link or link is None or not link.is_open() or self.hello is not None:
            return
        self._log(f"no hello after {HELLO_TIMEOUT_S:.0f} s, sending v", "#e65100")
        self.ready = True
        self._cmd(Cmd.HELLO)
        self._update_enabled()

    def _on_closed(self, reason: str) -> None:
        self.session.write("INFO", f"connection closed: {reason}")
        self._log(f"● {reason}", "#c62828")
        self.ready = False
        self._update_enabled()
        self._update_status()

    # ================================================================== incoming

    def _on_text_line(self, line: str) -> None:
        self.last_msg_t = time.monotonic()
        self._log(line if line else "", "#9e9e9e")

    def _on_message(self, msg: dict, raw: str) -> None:
        self.last_msg_t = time.monotonic()
        t = msg.get("t")
        if t == T_HELLO:
            self._on_hello(msg)
        elif t == T_STATE:
            self.state = msg
            self._apply_state()
            if self.show_json_check.isChecked():
                self._log(f"← {raw}", "#757575")
        elif t == T_READING:
            self._on_reading(msg)
            if self.show_json_check.isChecked():
                self._log(f"← {raw}", "#757575")
        elif t == T_TEST:
            self._on_test(msg)
        elif t == T_DETECT:
            self._on_detect(msg)
        elif t == T_CAL:
            self._on_cal(msg)
        elif t == T_CALPT:
            self.cal_view.add_point(msg)
            if self.show_json_check.isChecked():
                self._log(f"← {raw}", "#757575")
        elif t == T_ERROR:
            self._log(f"✗ error {msg.get('code', '?')}: {json.dumps(msg.get('msg', ''))}", "#c62828")
        else:
            self._log(f"? unknown message type: {raw}", "#e65100")

    def _on_hello(self, msg: dict) -> None:
        self.hello = msg
        self.ready = True
        self.last_seq = None  # firmware counters restart after a reset
        self._log(f"← hello {msg.get('fw', '?')} {msg.get('fw_ver', '?')} · board {msg.get('board', '?')} "
                  f"· proto {msg.get('proto', '?')}", "#1565c0")
        if msg.get("proto") != PROTO_VERSION:
            self._log(f"⚠ firmware speaks protocol {msg.get('proto')}, this GUI expects {PROTO_VERSION}", "#e65100")
        self._update_enabled()
        self._update_status()

    def _on_reading(self, msg: dict) -> None:
        ch = msg.get("ch")
        if not isinstance(ch, list) or len(ch) != NUM_CH:
            self._log(f"⚠ reading without 10 channels: {msg}", "#e65100")
            return
        sat = msg.get("sat") if isinstance(msg.get("sat"), list) else [0] * NUM_CH
        self.bars.set_reading(ch, sat, msg.get("fs", 65535))
        self.bars.set_stale(False)
        self.last_reading_t = time.monotonic()

        seq = msg.get("seq")
        if isinstance(seq, int):
            if self.last_seq is not None and seq > self.last_seq + 1:
                self.lost += seq - self.last_seq - 1
            self.last_seq = seq

        src = msg.get("src", "?")
        if msg.get("phase"):
            src += f" / {msg['phase']}"
        led = msg.get("led", "?")
        led_txt = f"LED {led} {msg.get('duty', 0)} %" if led != "off" else "LED off"
        n_sat = sum(1 for v in sat if v)
        sat_txt = f" · <b>{n_sat} saturated</b>" if n_sat else ""
        self.reading_info.setText(f"#{seq} · {src} · {led_txt} · gain {msg.get('gain', '?')} "
                                  f"· fs {msg.get('fs', '?')}{sat_txt}")

    def _on_test(self, msg: dict) -> None:
        kind = msg.get("kind", "?")
        if kind == "cal":
            step = (f"step {msg.get('step', '?')}/{msg.get('steps', '?')}, "
                    f"run {msg.get('run', '?')}/{msg.get('runs', '?')}")
            self._on_cal_progress(msg)
        else:
            p = msg.get("pass")
            step = (f"run {msg.get('run', '?')}/{msg.get('runs', '?')}, "
                    + ("first test" if p == 0 else f"sweep pass {p}"))
        if kind != "cal" or self.show_json_check.isChecked():  # 550 lines per calibration
            self._log(f"← test #{msg.get('seq', '?')} ({kind}, {step}) done", "#1565c0")
        has_net = "net_blue" in msg
        self.test_info.setText(
            f"Test #{msg.get('seq', '?')} · {kind} · {step} · gain {msg.get('gain', '?')} · fs {msg.get('fs', '?')} "
            f"· duty blue {msg.get('duty', {}).get('blue', '?')} % / amber {msg.get('duty', {}).get('amber', '?')} % "
            f"· n {msg.get('n', '?')} · saturated: {'yes' if msg.get('sat') else 'no'}"
            + ("" if has_net or kind == "cal" else " · net: no usable calibration point"))
        for col, key in enumerate(TEST_COLUMNS):
            values = msg.get(key)
            for row in range(NUM_CH):
                text = ""
                if isinstance(values, list) and row < len(values):
                    text = str(values[row])
                item = QTableWidgetItem(text)
                item.setTextAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)
                self.test_table.setItem(row, col, item)

    def _on_cal_progress(self, msg: dict) -> None:
        """Progress bar from the firmware's pct. The time left is a PC-side estimate."""
        pct = msg.get("pct") if isinstance(msg.get("pct"), int) else 0
        now = time.monotonic()
        if msg.get("step") == 1 and msg.get("run") == 1:
            self.cal_started_t = now
            self.cal_view.clear_points()
            self._log("← calibration started", "#2e7d32")
        left = ""
        if self.cal_started_t is not None and pct > 0:
            remaining_s = (now - self.cal_started_t) * (100 - pct) / pct
            left = f" · about {max(1, round(remaining_s / 60))} min left"
        duty = msg.get("duty", {}) if isinstance(msg.get("duty"), dict) else {}
        self.cal_bar.setValue(max(0, min(100, pct)))
        self.cal_bar.setFormat(f"Calibrating {pct} % · gain {msg.get('gain', '?')} · duty {duty.get('blue', '?')} % "
                               f"· run {msg.get('run', '?')}/{msg.get('runs', '?')}{left}")

    def _on_detect(self, msg: dict) -> None:
        self.last_detect = msg
        self.last_detect_t = time.monotonic()
        self._show_banner(msg, stale=False)
        votes = self._votes_text(msg)
        self._log(f"← detect: {msg.get('state', '?')} · {msg.get('label', '')} · {self._why_text(msg)}"
                  + (f" · votes {votes}" if votes else ""), "#ad1457")

    def _on_cal(self, msg: dict) -> None:
        self.last_cal = msg
        ok = bool(msg.get("ok"))
        src = msg.get("src", "?")
        label = str(msg.get("label", ""))
        usable = msg.get("usable", {}) if isinstance(msg.get("usable"), dict) else {}
        self._log(f"← cal ({src}): {'passed' if ok else 'FAILED'} · {label} · usable blue "
                  f"{usable.get('blue', '?')}, amber {usable.get('amber', '?')} · saved "
                  f"{json.dumps(msg.get('saved'))}", "#2e7d32" if ok else "#c62828")
        self.cal_view.set_summary(msg)
        self._apply_state()

        if src == "run":
            self.cal_bar.setVisible(False)
            self._show_cal_result(ok, label)
        elif ok and not self.cal_table_asked:
            # Once per connection: fills the Calibration tab and puts the whole table in the
            # session log at the start of every connection.
            self._request_cal_table()

    def _request_cal_table(self) -> None:
        self.cal_table_asked = True
        self._cmd(Cmd.CAL_TABLE)

    def _show_cal_result(self, ok: bool, label: str) -> None:
        """Non-blocking popup with the firmware's verdict (the GUI does not judge it)."""
        if self.cal_box is not None:
            self.cal_box.close()
        text = label
        if ok:
            text += ("\n\nEvery gain and LED duty from 10 % to 100 % was calibrated. Settings can be "
                     "changed freely; the Calibration tab shows which ones are usable.")
        box = QMessageBox(QMessageBox.Icon.Information if ok else QMessageBox.Icon.Warning,
                          "Calibration", text, QMessageBox.StandardButton.Ok, self)
        box.open()
        self.cal_box = box

    # ================================================================== state -> widgets

    def _apply_state(self) -> None:
        """Set every control from the latest state message (or clear them if none)."""
        s = self.state
        self._updating = True
        try:
            led = s.get("led") if s else None
            self.blue_btn.setChecked(led == "blue")
            self.amber_btn.setChecked(led == "amber")
            self.off_btn.setChecked(led == "off")
            self.cycle_btn.setChecked(bool(s and s.get("cycle")))
            self.stream_btn.setChecked(bool(s and s.get("stream")))
            self.auto_btn.setChecked(bool(s and s.get("auto")))

            duty = s.get("duty", {}) if s else {}
            for slider, label, key in ((self.blue_slider, self.blue_value, "blue"),
                                       (self.amber_slider, self.amber_value, "amber")):
                if isinstance(duty.get(key), int) and not slider.isSliderDown():
                    slider.setValue(duty[key])
                    label.setText(f"{duty[key]} %")

            self.gain_label.setText(str(s.get("gain", "–")) if s else "–")
            if s:
                ok = s.get("sensor_ok")
                ok_txt = "<span style='color:#2e7d32'>OK</span>" if ok else "<b style='color:#c62828'>NOT FOUND</b>"
                self.sensor_label.setText(f"sensor: {ok_txt} · fs {s.get('fs', '?')} "
                                          f"· atime {s.get('atime', '?')} / astep {s.get('astep', '?')}")
                self.cal_label.setText(self._cal_text(s))
                self.cal_bar.setVisible(bool(s.get("calibrating")))
                duty = s.get("duty", {}) if isinstance(s.get("duty"), dict) else {}
                self.cal_view.set_current(s.get("gain"), duty.get("blue"), duty.get("amber"))
                if not s.get("busy"):
                    busy_txt = "busy: no"
                elif s.get("calibrating"):
                    busy_txt = "busy: <b>yes</b> (calibrating)"
                elif s.get("auto"):
                    busy_txt = "busy: <b>yes</b> (auto test)"
                else:
                    busy_txt = "busy: <b>yes</b>"
                self.busy_label.setText(busy_txt)
            else:
                self.sensor_label.setText("sensor: –")
                self.cal_label.setText("calibration: –")
                self.busy_label.setText("busy: –")
        finally:
            self._updating = False
        self._update_enabled()

    def _cal_text(self, s: dict) -> str:
        """Calibration status as the firmware reports it (state message)."""
        if s.get("calibrating"):
            return "calibration: <b>running</b> (see progress bar)"
        if not s.get("cal"):
            return "calibration: <b style='color:#c62828'>✗ none</b> (detection stays uncertain)"
        if s.get("cal_match"):
            return "calibration: <span style='color:#2e7d32'>✓ covers the current gain and duties</span>"
        return ("calibration: <b style='color:#e65100'>⚠ no usable point for the current gain / "
                "duties</b> (see Calibration tab)")

    def _update_enabled(self) -> None:
        is_open = self.link is not None and self.link.is_open()
        ready = is_open and self.ready
        busy = bool(self.state and self.state.get("busy"))

        normal = (self.blue_btn, self.amber_btn, self.off_btn, self.cycle_btn, self.blue_slider,
                  self.amber_slider, self.read_btn, self.stream_btn, self.gain_down_btn,
                  self.gain_up_btn, self.scan_btn, self.test_btn, self.calibrate_btn,
                  self.clear_cal_btn, self.cal_view.read_btn)
        for w in normal:
            w.setEnabled(ready and not busy)
        for w in (self.auto_btn, self.abort_btn):  # accepted while busy
            w.setEnabled(ready)
        self.send_edit.setEnabled(is_open)
        self.send_btn.setEnabled(is_open)

        self.connect_btn.setText("Disconnect" if is_open else "Connect")
        self.port_combo.setEnabled(not is_open and not self.fake_check.isChecked())
        self.refresh_btn.setEnabled(not is_open)
        self.fake_check.setEnabled(not is_open)

    # ================================================================== status & stale

    def _on_status_timer(self) -> None:
        now = time.monotonic()
        s = self.state or {}
        stream_stale = bool(s.get("stream")) and (
            self.last_reading_t is None or now - self.last_reading_t > STREAM_STALE_S)
        self.bars.set_stale(stream_stale and self.last_reading_t is not None)

        if self.last_detect is not None:
            auto_ms = s.get("auto_ms", 5000)
            stale = bool(s.get("auto")) and now - (self.last_detect_t or now) > 2 * auto_ms / 1000.0
            self._show_banner(self.last_detect, stale)
        self._update_status()
        self._update_label_info()

    def _update_status(self) -> None:
        is_open = self.link is not None and self.link.is_open()
        if not is_open:
            self.status_label.setText("<span style='color:#c62828'>●</span> Not connected")
            return
        parts = [f"Connected to {html.escape(self.link.description())}"]
        if self.hello:
            parts.append(f"{html.escape(str(self.hello.get('fw', '?')))} {html.escape(str(self.hello.get('fw_ver', '?')))}")
            parts.append(html.escape(str(self.hello.get("board", "?"))))
            proto = self.hello.get("proto")
            if proto == PROTO_VERSION:
                parts.append(f"proto {proto}")
            else:
                parts.append(f"<b style='color:#e65100'>proto {proto} (GUI expects {PROTO_VERSION})</b>")
        else:
            parts.append("<i>waiting for hello…</i>")
        if self.last_msg_t is not None:
            parts.append(f"last message {time.monotonic() - self.last_msg_t:.1f} s ago")
        parts.append(f"lost {self.lost}")
        dot = "#2e7d32" if self.hello else "#ffb300"
        self.status_label.setText(f"<span style='color:{dot}'>●</span> " + " · ".join(parts))

    # ================================================================== banner

    @staticmethod
    def _why_text(msg: dict) -> str:
        why = msg.get("why")
        if not isinstance(why, dict):
            return ""
        # Shown as sent: strings plain, everything else in JSON form (true / false, numbers).
        return " · ".join(f"{k} {v if isinstance(v, str) else json.dumps(v)}" for k, v in why.items())

    @staticmethod
    def _votes_text(msg: dict) -> str:
        votes = msg.get("votes")
        if not isinstance(votes, dict):
            return ""
        return ", ".join(f"{k} {votes[k]}" for k in VOTE_NAMES if votes.get(k))

    def _show_banner(self, msg: dict | None, stale: bool) -> None:
        if msg is None:
            bg, fg = DETECT_COLORS["no_data"]
            title, detail = "NO DATA", "run a test to get a detection result"
        else:
            state = msg.get("state", "no_data")
            bg, fg = DETECT_COLORS.get(state, DETECT_COLORS["no_data"])
            title = str(msg.get("label", state)).upper()
            why = msg.get("why") if isinstance(msg.get("why"), dict) else {}
            if state == "confirm":
                title += f" ({why.get('run', '?')}/{why.get('runs', '?')})"
            votes = self._votes_text(msg)
            detail = (f"test #{msg.get('test_seq', '?')} · {self._why_text(msg)}"
                      + (f" · votes: {votes}" if votes else ""))
            if stale:
                bg, fg = STALE_COLORS
                title += " (STALE)"
        self.banner.setStyleSheet(f"background-color: {bg}; color: {fg}; border-radius: 6px; padding: 6px 12px;")
        self.banner.setText(f"<span style='font-size:15pt; font-weight:bold'>{html.escape(title)}</span>"
                            f"&nbsp;&nbsp;&nbsp;<span>{html.escape(detail)}</span>")

    # ================================================================== commands

    def _cmd(self, cmd: str) -> None:
        if self.link is None or not self.link.is_open():
            return
        self.link.send(cmd)
        self.session.write("TX", cmd)
        self._log(f"→ {cmd}", "#0277bd")
        # Undo the local click effect: buttons show the firmware's state, not our guess.
        if not self._updating:
            self._apply_state()

    def _on_send_clicked(self) -> None:
        text = self.send_edit.text().strip()
        if text:
            self._cmd(text)
            self.send_edit.clear()

    def _on_calibrate(self) -> None:
        answer = QMessageBox.information(
            self, "Calibrate",
            "Put the sensor in clean water and close the lid.\n\n"
            "Press OK to start. The firmware then measures every gain and every LED duty from "
            "10 % to 100 % by itself, checks the results and saves them. This takes about "
            "15 to 20 minutes; keep the sensor still and the lid closed until it is done.\n\n"
            "Abort stops it and keeps the previous calibration.",
            QMessageBox.StandardButton.Ok | QMessageBox.StandardButton.Cancel)
        if answer == QMessageBox.StandardButton.Ok:
            self._cmd(Cmd.CALIBRATE)

    def _on_clear_cal(self) -> None:
        answer = QMessageBox.question(
            self, "Clear calibration",
            "Forget the stored calibration? It is also erased from the firmware's flash.")
        if answer == QMessageBox.StandardButton.Yes:
            self._cmd(Cmd.CLEAR_CAL)

    # ================================================================== log

    def _log(self, text: str, color: str | None = None) -> None:
        stamp = time.strftime("%H:%M:%S")
        style = f"color:{color}; " if color else ""  # None: theme's normal text colour
        self.log_view.appendHtml(
            f"<span style='color:#9e9e9e'>{stamp}</span>&nbsp;&nbsp;"
            f"<span style='{style}white-space:pre'>{html.escape(text)}</span>")

    def _update_log_label(self) -> None:
        if self.session.ok:
            self.log_file_label.setText(f"log file: {self.session.path.name}")
            self.log_file_label.setToolTip(str(self.session.path))
        else:
            self.log_file_label.setText("<b style='color:#c62828'>no log file</b>")
            self.log_file_label.setToolTip(str(self.session.error))

    def closeEvent(self, event: QCloseEvent) -> None:
        if self.link is not None and self.link.is_open():
            self.link.close()
        self.session.close()
        super().closeEvent(event)
