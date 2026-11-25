"""Simulated firmware for `python -m sensor_console --fake`.

Behaves like the bench firmware described in docs/PROTOCOL.md (commands, busy rules, state,
errors, timings) so the GUI can be built and tested without hardware. The readings are made-up
numbers and the detection results are CANNED per fake sample: this is not a second
implementation of the firmware's detection rule.

Every message goes through the same line parser as real serial data (DeviceLink._handle_line).
"""

import json
import random
import re
import time

from PySide6.QtCore import QTimer

from .link import DeviceLink
from .protocol import ALLOWED_WHILE_BUSY, NUM_CH, PHASES, PROTO_VERSION, Cmd

GAINS = ("0.5x", "1x", "2x", "4x", "8x", "16x", "32x", "64x", "128x", "256x", "512x")
GAIN_FACTOR = (0.5, 1, 2, 4, 8, 16, 32, 64, 128, 256, 512)
LETTERS = frozenset("baoc+-rmgGstTxzZ?v")
MAX_CMD = 32

ATIME, ASTEP = 29, 599
FS = min((ATIME + 1) * (ASTEP + 1), 65535)  # 18000
READ_MS, SETTLE_MS, SAMPLES_PER_PHASE = 110, 20, 4
STREAM_MS, AUTO_MS, CYCLE_MS = 200, 5000, 2000
PHASE_LED = ("off", "blue", "off", "amber")

# Made-up counts at gain 64x and 100 % duty.
DARK = (120, 110, 105, 130, 140, 150, 160, 170, 600, 90)
BLUE_LIGHT = (800, 9000, 14000, 2500, 600, 300, 250, 250, 20000, 150)
AMBER_LIGHT = (100, 80, 120, 400, 2500, 15000, 2500, 600, 18000, 200)

# Fake samples: (name, extra F8 under blue, extra F7 under amber, canned state, canned label)
SAMPLES = (
    ("clean water", 0, 0, "clear", "No algae signal"),
    ("chlorella", 900, 80, "algae", "Algae, not clearly cyanobacteria"),
    ("spirulina", 800, 700, "cyano", "Cyanobacteria likely"),
)


class FakeDevice(DeviceLink):
    def __init__(self):
        super().__init__()
        self._open = False
        self._timer = QTimer(self)
        self._timer.setInterval(10)
        self._timer.timeout.connect(self._tick)
        self._reset()

    # ---- DeviceLink interface ----

    def description(self) -> str:
        return "fake device"

    def is_open(self) -> bool:
        return self._open

    def open(self) -> None:
        if self._open:
            return
        self._reset()
        self._open = True
        self.opened.emit("fake device")
        QTimer.singleShot(250, self._boot)  # like the board resetting when the port opens

    def close(self) -> None:
        self._open = False
        self._timer.stop()
        self.closed.emit("disconnected")

    def send(self, cmd: str) -> None:
        if self._open:
            QTimer.singleShot(5, lambda: self._receive(cmd + "\n"))

    # ---- simulated firmware ----

    def _reset(self) -> None:
        self.t0 = time.monotonic()
        self.led = "off"
        self.duty = {"blue": 50, "amber": 50}
        self.cycle = False
        self.cycle_step = 0
        self.cycle_t = 0
        self.stream = False
        self.stream_t = 0
        self.auto = False
        self.auto_t = 0
        self.gain = 7
        self.blank = None  # (diff_blue, diff_amber) when stored
        self.seq = None    # dict while a test sequence runs
        self.single_due = None
        self.reading_seq = 0
        self.test_seq = 0
        self.buf = ""
        self.too_long = False
        self.last_state = None
        self.sample = random.choice(SAMPLES)

    def _ms(self) -> int:
        return int((time.monotonic() - self.t0) * 1000)

    def _line(self, text: str) -> None:
        self._handle_line(text)

    def _json(self, obj: dict) -> None:
        self._handle_line(json.dumps(obj, separators=(",", ":")))

    def _boot(self) -> None:
        if not self._open:
            return
        self._line("ets Jan  8 2013,rst cause:2, boot mode:(3,6)")
        self._line("���")
        self._line("")
        self._line("Bacteria sensor bench firmware 0.2.0 (FAKE DEVICE). Type ? for help.")
        self._hello()
        self._state()
        self._timer.start()

    def _hello(self) -> None:
        self._json({"t": "hello", "fw": "sensor-test", "fw_ver": "0.2.0-fake",
                    "proto": PROTO_VERSION, "board": "fake"})

    def _busy(self) -> bool:
        return self.seq is not None or self.auto

    def _state_dict(self) -> dict:
        return {"t": "state", "led": self.led, "duty": dict(self.duty), "cycle": self.cycle,
                "stream": self.stream, "stream_ms": STREAM_MS, "busy": self._busy(),
                "auto": self.auto, "auto_ms": AUTO_MS, "blank": self.blank is not None,
                "gain": GAINS[self.gain], "atime": ATIME, "astep": ASTEP, "fs": FS,
                "sensor_ok": True}

    def _state(self) -> None:
        s = self._state_dict()
        self.last_state = s
        self._json(s)

    def _error(self, code: str, msg: str) -> None:
        self._json({"t": "error", "code": code, "msg": msg})

    def _values(self, led: str) -> tuple[list[int], list[int]]:
        """Made-up channel counts for one reading with this LED on."""
        g = GAIN_FACTOR[self.gain] / 64.0
        _, extra_f8, extra_f7, _, _ = self.sample
        ch = []
        for i in range(NUM_CH):
            v = float(DARK[i])
            if led == "blue":
                k = self.duty["blue"] / 100.0
                v += BLUE_LIGHT[i] * k + (extra_f8 * k if i == 7 else 0)
            elif led == "amber":
                k = self.duty["amber"] / 100.0
                v += AMBER_LIGHT[i] * k + (extra_f7 * k if i == 6 else 0) + (extra_f7 * 0.3 * k if i == 7 else 0)
            v *= g * random.uniform(0.98, 1.02)
            ch.append(max(0, min(FS, int(v))))
        return ch, [1 if v >= FS else 0 for v in ch]

    def _reading(self, src: str, led: str, phase: str | None = None, ch=None, sat=None) -> None:
        if ch is None:
            ch, sat = self._values(led)
        self.reading_seq += 1
        msg = {"t": "reading", "seq": self.reading_seq, "ms": self._ms(), "src": src}
        if phase is not None:
            msg["phase"] = phase
        msg.update({"led": led, "duty": self.duty.get(led, 0), "gain": GAINS[self.gain],
                    "fs": FS, "sat": sat, "ch": ch})
        self._json(msg)

    # ---- command input (same rules as the firmware parser) ----

    def _receive(self, chars: str) -> None:
        for c in chars:
            if c in "\r\n":
                if self.too_long:
                    self._error("line_too_long", self.buf)
                elif self.buf:
                    self._command_line(self.buf)
                self.buf = ""
                self.too_long = False
                continue
            if self.too_long:
                continue
            if not self.buf:
                if c == " ":
                    continue
                if c in LETTERS:
                    self._command(c)
                    continue
            if len(self.buf) >= MAX_CMD:
                self.too_long = True
                continue
            self.buf += c

    def _command_line(self, line: str) -> None:
        m = re.fullmatch(r"p([ba])(\d{1,3})", line)
        if m is None:
            if re.match(r"p[ba]", line):
                self._error("bad_argument", line)
            else:
                self._error("unknown_command", line)
            return
        value = int(m.group(2))
        if value > 100:
            self._error("bad_argument", line)
            return
        if self._busy():
            self._error("busy", line)
            return
        self.duty["blue" if m.group(1) == "b" else "amber"] = value
        self._state()

    def _command(self, c: str) -> None:
        now = self._ms()
        if self._busy() and c not in ALLOWED_WHILE_BUSY:
            self._error("busy", c)
            return

        if c in (Cmd.BLUE, Cmd.AMBER, Cmd.OFF):
            self.cycle = False
            self.led = {"b": "blue", "a": "amber", "o": "off"}[c]
        elif c == Cmd.CYCLE:
            self.cycle = not self.cycle
            if self.cycle:
                self.cycle_step = 0
                self._cycle_step(now)
            else:
                self.led = "off"
        elif c in (Cmd.DUTY_UP, Cmd.DUTY_DOWN):
            if self.led == "off":
                self._error("no_active_bank", c)
                return
            step = 10 if c == Cmd.DUTY_UP else -10
            self.duty[self.led] = max(0, min(100, self.duty[self.led] + step))
        elif c == Cmd.READ:
            self.single_due = now + READ_MS
            return  # answered with a reading, no state
        elif c == Cmd.STREAM:
            self.stream = not self.stream
            self.stream_t = now - STREAM_MS
        elif c in (Cmd.GAIN_DOWN, Cmd.GAIN_UP):
            self.gain = max(0, min(len(GAINS) - 1, self.gain + (1 if c == Cmd.GAIN_UP else -1)))
        elif c == Cmd.I2C_SCAN:
            self._line("Scanning I2C...")
            self._line("  Device at 0x39 (AS7341)")
        elif c in (Cmd.TEST, Cmd.STORE_BLANK):
            self._start_sequence("blank" if c == Cmd.STORE_BLANK else "sample", now)
        elif c == Cmd.AUTO_TEST:
            if self.auto:
                self.auto = False
            else:
                self.auto = True
                self.stream = False
                self.cycle = False
                self.auto_t = now - AUTO_MS
        elif c == Cmd.ABORT:
            self.seq = None
            self.auto = False
            self.single_due = None
            self.led = "off"
        elif c == Cmd.CLEAR_BLANK:
            self.blank = None
        elif c == Cmd.HELP:
            for text in ("", "Bacteria sensor bench firmware 0.2.0 (FAKE DEVICE)",
                         "LEDs:   b blue, a amber, o off, c cycle, + / - duty, pb<0-100> / pa<0-100>",
                         "Sensor: r read once, m stream on/off, g / G gain down / up, s I2C scan",
                         "Test:   t test, T auto test, x abort, z store blank, Z clear blank",
                         "Other:  ? help, v hello"):
                self._line(text)
        elif c == Cmd.HELLO:
            self._hello()
        self._state()

    def _cycle_step(self, now: int) -> None:
        self.led = ("blue", "off", "amber", "off")[self.cycle_step]
        self.cycle_step = (self.cycle_step + 1) % 4
        self.cycle_t = now

    def _start_sequence(self, kind: str, now: int) -> None:
        self.stream = False
        self.cycle = False
        self.single_due = None
        if kind == "sample":
            self.sample = random.choice(SAMPLES)
            self._line(f"[fake] sample in the box: {self.sample[0]}")
        else:
            self._line("[fake] blank: assuming clean water in the box")
            self.sample = SAMPLES[0]
        self.seq = {"kind": kind, "phase": 0, "t": now, "raw": [], "sat": False}
        self.led = PHASE_LED[0]

    def _finish_sequence(self) -> None:
        seq = self.seq
        self.seq = None
        self.led = "off"
        self.test_seq += 1
        dark1, blue, dark2, amber = seq["raw"]
        diff_b = [b - d for b, d in zip(blue, dark1)]
        diff_a = [a - d for a, d in zip(amber, dark2)]
        msg = {"t": "test", "seq": self.test_seq, "ms": self._ms(), "kind": seq["kind"],
               "gain": GAINS[self.gain], "fs": FS, "duty": dict(self.duty),
               "n": SAMPLES_PER_PHASE, "sat": seq["sat"], "dark1": dark1, "blue": blue,
               "dark2": dark2, "amber": amber, "diff_blue": diff_b, "diff_amber": diff_a}
        if seq["kind"] == "blank":
            self.blank = (diff_b, diff_a)
            self._json(msg)
            return
        if self.blank is not None:
            msg["net_blue"] = [d - b for d, b in zip(diff_b, self.blank[0])]
            msg["net_amber"] = [d - b for d, b in zip(diff_a, self.blank[1])]
        self._json(msg)

        # Canned decision for the fake sample (not the firmware rule).
        name, extra_f8, extra_f7, state, label = self.sample
        if seq["sat"]:
            state, label = "uncertain", "Uncertain"
        chl = int(extra_f8 * self.duty["blue"] / 100 * random.uniform(0.9, 1.1))
        pc = int(extra_f7 * self.duty["amber"] / 100 * random.uniform(0.9, 1.1))
        why = {"chl": chl, "pc": pc, "ratio_pct": (pc * 100 // chl) if chl > 0 else 0,
               "blank": self.blank is not None, "fake_sample": name}
        if seq["sat"]:
            why["reason"] = "saturated"
        self._json({"t": "detect", "test_seq": self.test_seq, "state": state,
                    "label": label, "why": why})

    def _tick(self) -> None:
        if not self._open:
            return
        now = self._ms()

        if self.single_due is not None and now >= self.single_due:
            self.single_due = None
            self._reading("single", self.led)

        if self.seq is not None and now - self.seq["t"] >= SETTLE_MS + SAMPLES_PER_PHASE * READ_MS:
            p = self.seq["phase"]
            ch, sat = self._values(PHASE_LED[p])
            self.seq["raw"].append(ch)
            self.seq["sat"] = self.seq["sat"] or any(sat)
            self._reading("test", PHASE_LED[p], PHASES[p], ch, sat)
            if p + 1 < len(PHASES):
                self.seq["phase"] = p + 1
                self.seq["t"] = now
                self.led = PHASE_LED[p + 1]
            else:
                self._finish_sequence()

        if self.cycle and now - self.cycle_t >= CYCLE_MS:
            self._cycle_step(now)

        if self.stream and self.seq is None and now - self.stream_t >= STREAM_MS:
            self.stream_t = now
            self._reading("stream", self.led)

        if self.auto and self.seq is None and now - self.auto_t >= AUTO_MS:
            self.auto_t = now
            self._start_sequence("sample", now)

        if self._state_dict() != self.last_state:
            self._state()
