"""Simulated firmware for `python -m sensor_console --fake`.

Behaves like the bench firmware described in docs/PROTOCOL.md (commands, busy rules, state,
errors, calibration grid, confirmation sweep) so the GUI can be built and tested without hardware.
The readings are made-up numbers, and the detection and calibration results are CANNED or
random: this is not a second implementation of the firmware's detection rule or checks.
The calibration runs on a faster clock than the real one (seconds, not minutes).

Every message goes through the same line parser as real serial data (DeviceLink._handle_line).
"""

import json
import random
import re
import time

from PySide6.QtCore import QTimer

from .link import DeviceLink
from .protocol import (
    ALLOWED_WHILE_BUSY, CAL_DUTIES, CAL_GAINS, NUM_CH, PHASES, PROTO_VERSION, VOTE_NAMES, Cmd,
)

FW_VER = "0.7.0-fake"
GAINS = CAL_GAINS
GAIN_FACTOR = (0.5, 1, 2, 4, 8, 16, 32, 64, 128, 256, 512)
LETTERS = frozenset("baoc+-rmgGstTxzZk?v")
MAX_CMD = 32

ATIME, ASTEP = 29, 599
FS = min((ATIME + 1) * (ASTEP + 1), 65535)  # 18000
READ_MS, SETTLE_MS, SAMPLES_PER_PHASE = 110, 20, 4
CAL_PHASE_MS = 15  # fake calibration phase time (the real one is ~460 ms)
STREAM_MS, AUTO_MS, CYCLE_MS = 200, 5000, 2000
CAL_RUNS = 2  # the real firmware uses 5 runs per calibration step
SWEEP_DUTIES, SWEEP_PASSES = (30, 50, 70, 100), 2  # same plan as the firmware (user's gain)
SAT_LIMIT = FS * 75 // 100  # like the firmware: counts from 75 % of fs are saturated
PHASE_LED = ("off", "blue", "off", "amber")
F3, F6, F7, F8, CLEAR_CH = 2, 5, 6, 7, 8

# Made-up counts at gain 64x and 100 % duty (like the bench: about half of fs at 512x).
DARK = (15, 14, 13, 16, 17, 19, 20, 21, 75, 11)
BLUE_LIGHT = (100, 1125, 1750, 310, 75, 38, 30, 30, 2500, 20)
AMBER_LIGHT = (12, 10, 15, 50, 310, 1900, 310, 75, 2250, 25)

# Canned results. A run: (run_state, run_reason or None, vote). Final: (state, label, reason).
R_CLEAR = ("clear", None, "clear")
R_ALGAE = ("algae", None, "algae")
R_CYANO = ("cyano", None, "cyano")
R_MOVING = ("uncertain", "moving", "invalid")
R_NEAR = ("uncertain", "near_threshold", "near")
CONFIRM_LABEL = "Signal seen, confirming at other LED power"
LABELS = {"clear": "No cyanobacteria signal", "algae": "No cyanobacteria signal (other algae seen)",
          "cyano": "Cyanobacteria likely",
          "moving": "Uncertain: water moving during the test, keep the sample still",
          "near_threshold": "Uncertain: too close to the cyanobacteria threshold",
          "inconsistent": "Uncertain: results differ between LED power levels",
          "low_reflection": "Uncertain: too little LED light comes back from the sample",
          "saturated": "Uncertain: sensor saturated", "not_calibrated": "Uncertain: not calibrated",
          "no_cal_point": "Uncertain: no usable calibration for this gain / duty",
          "few_valid": "Uncertain: too few power levels gave an answer"}

# Fake samples: (name, extra F8 under blue, extra F7 under amber, canned run results (cycled),
# canned final answer (state, reason or None), canned ratio rises in % (chl_blue, chl_amber,
# pc_amber)). Only the first run decides whether a sweep runs.
SAMPLES = (
    ("clean water", 0, 0, [R_CLEAR], ("clear", None), (1, 0, -1)),
    ("chlorella", 120, 10, [R_ALGAE], ("algae", None), (80, 45, -3)),
    ("spirulina", 10, 90, [R_CYANO, R_CYANO, R_CYANO, R_NEAR], ("cyano", None), (15, 280, 50)),
    ("spirulina + chlorella", 60, 70, [R_CYANO], ("cyano", None), (60, 230, 35)),
    ("moving water", 0, 0, [R_MOVING, R_CLEAR, R_CLEAR], ("clear", None), (5, 2, 40)),
    ("borderline", 5, 40, [R_NEAR, R_CYANO, R_CLEAR], ("uncertain", "inconsistent"), (5, 100, 20)),
)

# Imitates the firmware's flash: the calibration survives disconnect / reconnect.
# "points": {(led, gain index, duty index): calpt message}, "summary": cal message.
_flash: dict = {"points": None, "summary": None}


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
        self.user_gain = 7
        self.seq = None    # dict while a test sequence / calibration runs
        self.new_points: dict = {}
        self.dump: list = []  # calpt messages still to send for "k"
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
        self._line(f"Bacteria sensor bench firmware {FW_VER} (FAKE DEVICE). Type ? for help.")
        self._greeting()
        self._timer.start()

    def _greeting(self) -> None:
        self._json({"t": "hello", "fw": "sensor-test", "fw_ver": FW_VER,
                    "proto": PROTO_VERSION, "board": "fake"})
        self._state()
        if _flash["summary"] is not None:
            self._json(dict(_flash["summary"], src="stored", saved=True))

    def _busy(self) -> bool:
        return self.seq is not None or self.auto

    def _calibrating(self) -> bool:
        return self.seq is not None and self.seq["kind"] == "cal"

    def _point_ok(self, led: str, gain: int, duty: int) -> bool:
        """Like the firmware's lookup: duty >= 10 %, and the grid point(s) around it usable."""
        points = _flash["points"]
        if points is None or duty < 10 or duty > 100:
            return False
        lo = duty // 10 - 1
        steps = [lo] if duty % 10 == 0 else [lo, lo + 1]
        return all(points.get((led, gain, s), {}).get("status") == "ok" for s in steps)

    def _cal_match(self) -> bool:
        return (_flash["summary"] is not None and self._point_ok("blue", self.gain, self.duty["blue"])
                and self._point_ok("amber", self.gain, self.duty["amber"]))

    def _state_dict(self) -> dict:
        return {"t": "state", "led": self.led, "duty": dict(self.duty), "cycle": self.cycle,
                "stream": self.stream, "stream_ms": STREAM_MS, "busy": self._busy(),
                "auto": self.auto, "auto_ms": AUTO_MS, "calibrating": self._calibrating(),
                "cal": _flash["summary"] is not None, "cal_match": self._cal_match(),
                "gain": GAINS[self.gain], "atime": ATIME, "astep": ASTEP, "fs": FS,
                "sensor_ok": True}

    def _state(self) -> None:
        s = self._state_dict()
        self.last_state = s
        self._json(s)

    def _error(self, code: str, msg: str) -> None:
        self._json({"t": "error", "code": code, "msg": msg})

    def _values(self, led: str, duty: int | None = None) -> tuple[list[int], list[int]]:
        """Made-up channel counts for one reading with this LED on."""
        g = GAIN_FACTOR[self.gain] / 64.0
        extra_f8, extra_f7 = self.sample[1], self.sample[2]
        if duty is None:
            duty = self.duty.get(led, 0)
        k = duty / 100.0
        ch = []
        for i in range(NUM_CH):
            v = float(DARK[i])
            if led == "blue":
                v += BLUE_LIGHT[i] * k + (extra_f8 * k if i == F8 else 0)
            elif led == "amber":
                v += AMBER_LIGHT[i] * k + (extra_f7 * k if i == F7 else 0) + (extra_f7 * 0.3 * k if i == F8 else 0)
            v *= g * random.uniform(0.99, 1.01)
            ch.append(max(0, min(FS, int(v))))
        return ch, [1 if v >= SAT_LIMIT else 0 for v in ch]

    def _reading(self, src: str, led: str, phase: str | None = None, ch=None, sat=None,
                 duty: int | None = None) -> None:
        if ch is None:
            ch, sat = self._values(led)
        self.reading_seq += 1
        msg = {"t": "reading", "seq": self.reading_seq, "ms": self._ms(), "src": src}
        if phase is not None:
            msg["phase"] = phase
        msg.update({"led": led, "duty": self.duty.get(led, 0) if duty is None else duty,
                    "gain": GAINS[self.gain], "fs": FS, "sat": sat, "ch": ch})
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
        elif c == Cmd.TEST:
            self._start_sample(now)
        elif c == Cmd.CALIBRATE:
            self._start_calibration(now)
        elif c == Cmd.CAL_TABLE:
            if _flash["points"] is None:
                self._error("bad_argument", "no calibration stored")
            else:
                self.dump = [msg for _, msg in sorted(_flash["points"].items(),
                                                       key=lambda kv: (kv[0][0] != "blue", kv[0][1], kv[0][2]))]
                self.dump.append(dict(_flash["summary"], src="stored", saved=True))
            return  # answered with calpt lines, no state
        elif c == Cmd.AUTO_TEST:
            if self.auto:
                self.auto = False
            else:
                self.auto = True
                self.stream = False
                self.cycle = False
                self.auto_t = now - AUTO_MS
        elif c == Cmd.ABORT:
            if self.seq is not None:
                self.gain = self.user_gain  # calibration: back to the user's gain
            self.seq = None
            self.auto = False
            self.single_due = None
            self.led = "off"
        elif c == Cmd.CLEAR_CAL:
            _flash["points"] = None
            _flash["summary"] = None
            self.dump = []
        elif c == Cmd.HELP:
            for text in ("", f"Bacteria sensor bench firmware {FW_VER} (FAKE DEVICE)",
                         "LEDs:   b blue, a amber, o off, c cycle, + / - duty, pb<0-100> / pa<0-100>",
                         "Sensor: r read once, m stream on/off, g / G gain down / up, s I2C scan",
                         "Test:   t test (confirms a signal at other LED power), T auto test on/off, x abort",
                         "Cal:    z calibrate every gain and duty (fake: ~15 s), Z clear,",
                         "        k send the stored calibration table",
                         "Other:  ? help, v hello"):
                self._line(text)
        elif c == Cmd.HELLO:
            self._greeting()
            return
        self._state()

    def _cycle_step(self, now: int) -> None:
        self.led = ("blue", "off", "amber", "off")[self.cycle_step]
        self.cycle_step = (self.cycle_step + 1) % 4
        self.cycle_t = now

    # ---- sequences ----

    def _stop_other_modes(self) -> None:
        self.stream = False
        self.cycle = False
        self.single_due = None

    def _start_sample(self, now: int) -> None:
        self._stop_other_modes()
        self.sample = random.choice(SAMPLES)
        self._line(f"[fake] sample in the box: {self.sample[0]}")
        self.user_gain = self.gain
        self.seq = {"kind": "sample", "run": 1, "runs": 1, "pass": 0, "plan": [],
                    "votes": dict.fromkeys(VOTE_NAMES, 0), "duty_b": self.duty["blue"],
                    "duty_a": self.duty["amber"], "phase_ms": SETTLE_MS + SAMPLES_PER_PHASE * READ_MS}
        self._next_sequence(now)

    def _sweep_plan(self) -> list[tuple[int, int]]:
        """Like the firmware: the sweep duties calibrated at the user's gain, 2 passes, the
        second reversed. Returns (duty, pass) per run."""
        one = [d for d in SWEEP_DUTIES
               if self._point_ok("blue", self.gain, d) and self._point_ok("amber", self.gain, d)]
        plan = []
        for p in range(SWEEP_PASSES):
            plan += [(d, p + 1) for d in (one if p % 2 == 0 else list(reversed(one)))]
        return plan

    def _start_calibration(self, now: int) -> None:
        self._stop_other_modes()
        self._line("[fake] calibration: assuming clean water in the box (fast fake clock)")
        self.sample = SAMPLES[0]
        self.user_gain = self.gain
        self.new_points = {}
        self.seq = {"kind": "cal", "gain": 0, "duty_i": 0, "run": 1, "phase_ms": CAL_PHASE_MS}
        self._begin_cal_step(now)

    def _begin_cal_step(self, now: int) -> None:
        seq = self.seq
        self.gain = seq["gain"]
        seq["duty_b"] = seq["duty_a"] = CAL_DUTIES[seq["duty_i"]]
        seq["run"] = 1
        seq["diffs"] = {"blue": [], "amber": []}
        seq["psat"] = {"blue": False, "amber": False}
        self._next_sequence(now)

    def _next_sequence(self, now: int) -> None:
        self.seq.update({"phase": 0, "t": now, "raw": [], "sat": [False] * 4})
        self.led = PHASE_LED[0]

    def _phase_duty(self, p: int) -> int:
        led = PHASE_LED[p]
        return self.seq["duty_b"] if led == "blue" else self.seq["duty_a"] if led == "amber" else 0

    def _test_msg(self, now: int) -> tuple[dict, list[int], list[int]]:
        seq = self.seq
        self.test_seq += 1
        dark1, blue, dark2, amber = seq["raw"]
        diff_b = [b - d for b, d in zip(blue, dark1)]
        diff_a = [a - d for a, d in zip(amber, dark2)]
        msg = {"t": "test", "seq": self.test_seq, "ms": self._ms(), "kind": seq["kind"]}
        if seq["kind"] == "cal":
            step = seq["gain"] * len(CAL_DUTIES) + seq["duty_i"] + 1
            steps = len(GAINS) * len(CAL_DUTIES)
            msg.update({"step": step, "steps": steps, "run": seq["run"], "runs": CAL_RUNS,
                        "pct": ((step - 1) * CAL_RUNS + seq["run"]) * 100 // (steps * CAL_RUNS)})
        else:
            msg.update({"run": seq["run"], "runs": seq["runs"], "pass": seq["pass"]})
        msg.update({"gain": GAINS[self.gain], "fs": FS,
                    "duty": {"blue": seq["duty_b"], "amber": seq["duty_a"]},
                    "n": SAMPLES_PER_PHASE, "sat": any(seq["sat"]), "dark1": dark1, "blue": blue,
                    "dark2": dark2, "amber": amber, "diff_blue": diff_b, "diff_amber": diff_a})
        if seq["kind"] == "sample":  # made-up: live cells' F8 creeps up while blue is on
            extra_f8 = self.sample[1]
            msg["rise_blue"] = [random.randint(-3, 3) if i != F8 else int(extra_f8 * random.uniform(0, 0.2))
                                for i in range(NUM_CH)]
            msg["rise_amber"] = [random.randint(-3, 3) for _ in range(NUM_CH)]
            msg["spread_blue"] = [abs(v) + random.randint(0, 3) for v in msg["rise_blue"]]
            msg["spread_amber"] = [abs(v) + random.randint(0, 3) for v in msg["rise_amber"]]
        return msg, diff_b, diff_a

    def _finish_sequence(self, now: int) -> None:
        if self.seq["kind"] == "cal":
            self._finish_cal_run(now)
        else:
            self._finish_sample(now)

    def _finish_sample(self, now: int) -> None:
        seq = self.seq
        db, da = seq["duty_b"], seq["duty_a"]
        cal_ok = (_flash["summary"] is not None and self._point_ok("blue", self.gain, db)
                  and self._point_ok("amber", self.gain, da))
        name, extra_f8, extra_f7, results, final, rises = self.sample

        # Canned decision for the fake sample (not the firmware rule).
        run_state, run_reason, vote = results[(seq["run"] - 1) % len(results)]
        if any(seq["sat"]):
            run_state, run_reason, vote = "uncertain", "saturated", "invalid"
        elif _flash["summary"] is None:
            run_state, run_reason, vote = "uncertain", "not_calibrated", "invalid"
        elif not cal_ok:
            run_state, run_reason, vote = "uncertain", "no_cal_point", "invalid"
        seq["votes"][vote] += 1

        # First test cyano or uncertain (not for lack of calibration / light): plan the sweep.
        if seq["run"] == 1 and (run_state == "cyano" or (
                run_state == "uncertain" and run_reason not in ("not_calibrated", "low_reflection"))):
            seq["plan"] = self._sweep_plan()
            seq["runs"] = 1 + len(seq["plan"])

        msg, diff_b, diff_a = self._test_msg(now)
        if cal_ok:  # canned blank: the stored point's (or lower neighbour's) blank
            pts = _flash["points"]
            pb = pts[("blue", self.gain, db // 10 - 1)]["blank"]
            pa = pts[("amber", self.gain, da // 10 - 1)]["blank"]
            msg["net_blue"] = [d - b for d, b in zip(diff_b, pb)]
            msg["net_amber"] = [d - b for d, b in zip(diff_a, pa)]
        self._json(msg)
        last = seq["run"] >= seq["runs"]
        if not last:
            state, reason, label = "confirm", None, CONFIRM_LABEL
        elif seq["runs"] == 1:
            state, reason = run_state, run_reason
            label = LABELS[run_reason or run_state]
        else:
            state, reason = final
            label = LABELS[reason or state]

        why = {}
        if cal_ok:  # canned rises (made-up, not the firmware's ratio maths)
            jitter = lambda v: int(v * random.uniform(0.9, 1.1)) + random.randint(-2, 2)
            moving = run_reason == "moving"
            why.update({"chl_amber": jitter(rises[1]), "chl_amber_min": 100,
                        "chl_blue": jitter(rises[0]), "chl_blue_min": 40,
                        "pc_amber": jitter(rises[2]),
                        "refl_blue": random.randint(95, 105), "refl_amber": random.randint(80, 100),
                        "move_blue": random.randint(20, 60) if moving else random.randint(0, 3),
                        "move_amber": random.randint(20, 60) if moving else random.randint(0, 3)})
        why.update({"cal": cal_ok, "run": seq["run"], "runs": seq["runs"],
                    "pass": seq["pass"], "gain": GAINS[self.gain], "duty_blue": db, "duty_amber": da,
                    "run_state": run_state})
        if run_reason:
            why["run_reason"] = run_reason
        if reason:
            why["reason"] = reason
        why["fake_sample"] = name
        self._json({"t": "detect", "test_seq": self.test_seq, "state": state, "label": label,
                    "why": why, "votes": dict(seq["votes"])})

        if not last:
            duty, p = seq["plan"][seq["run"] - 1]
            seq.update({"run": seq["run"] + 1, "pass": p, "duty_b": duty, "duty_a": duty})
            self._next_sequence(now)
        else:
            self.seq = None
            self.led = "off"

    def _finish_cal_run(self, now: int) -> None:
        seq = self.seq
        msg, diff_b, diff_a = self._test_msg(now)
        self._json(msg)
        seq["diffs"]["blue"].append(diff_b)
        seq["diffs"]["amber"].append(diff_a)
        sat_b = seq["sat"][0] or seq["sat"][1]
        sat_a = seq["sat"][2] or seq["sat"][3]
        seq["psat"]["blue"] |= sat_b
        seq["psat"]["amber"] |= sat_a
        if seq["run"] < CAL_RUNS and not (sat_b and sat_a):
            seq["run"] += 1
            self._next_sequence(now)
            return

        # Canned point results: mean of the runs, random noise, made-up threshold.
        g, di = seq["gain"], seq["duty_i"]
        for led, seen_ch in (("blue", F3), ("amber", F6)):
            runs = seq["diffs"][led]
            blank = [sum(r[i] for r in runs) // len(runs) for i in range(NUM_CH)]
            if seq["psat"][led]:
                status = "saturated"
            elif blank[seen_ch] < 30:
                status = "weak"
            else:
                status = "ok"
            pt = {"t": "calpt", "led": led, "gain": GAINS[g], "duty": CAL_DUTIES[di], "status": status}
            if status == "ok":  # made-up: low light gives a higher (noise) threshold
                base = 40 if led == "blue" else 100
                pt["min_pct"] = max(base, int(2000 / max(1, blank[F8])))
            pt.update({"blank": blank, "sd": [random.randint(1, 20) for _ in range(NUM_CH)]})
            self.new_points[(led, g, di)] = pt
            self._json(pt)

        if seq["psat"]["blue"] and seq["psat"]["amber"]:  # higher duties saturate too: skip
            for d in range(di + 1, len(CAL_DUTIES)):
                for led in ("blue", "amber"):
                    self.new_points[(led, g, d)] = {"status": "saturated", "skipped": True}
            seq["duty_i"] = len(CAL_DUTIES)
        else:
            seq["duty_i"] += 1
        if seq["duty_i"] >= len(CAL_DUTIES):
            seq["duty_i"] = 0
            seq["gain"] += 1
        if seq["gain"] < len(GAINS):
            self._begin_cal_step(now)
        else:
            self._finish_calibration()

    def _finish_calibration(self) -> None:
        self.seq = None
        self.led = "off"
        self.gain = self.user_gain
        letter = {"ok": "o", "saturated": "s", "weak": "w"}
        grids, usable = {}, {}
        for led in ("blue", "amber"):
            grids[led] = ["".join(letter[self.new_points.get((led, g, d), {"status": "weak"})["status"]]
                                  for d in range(len(CAL_DUTIES))) for g in range(len(GAINS))]
            usable[led] = sum(row.count("o") for row in grids[led])
        n = usable["blue"] + usable["amber"]
        summary = {"t": "cal", "src": "run", "ok": True, "reason": "",
                   "label": f"Calibration passed: {n} of {2 * len(GAINS) * len(CAL_DUTIES)} points usable",
                   "saved": True, "runs": CAL_RUNS, "fs": FS, "gains": list(GAINS),
                   "duties": list(CAL_DUTIES), "usable": usable, "blue": grids["blue"],
                   "amber": grids["amber"]}
        _flash["points"] = {k: v for k, v in self.new_points.items() if not v.get("skipped")}
        _flash["summary"] = {k: v for k, v in summary.items() if k != "src"}
        self._json(summary)

    def _tick(self) -> None:
        if not self._open:
            return
        now = self._ms()

        if self.single_due is not None and now >= self.single_due:
            self.single_due = None
            self._reading("single", self.led)

        if self.dump:  # "k": one calpt per tick, then the summary
            self._json(self.dump.pop(0))

        if self.seq is not None and now - self.seq["t"] >= self.seq["phase_ms"]:
            p = self.seq["phase"]
            duty = self._phase_duty(p)
            ch, sat = self._values(PHASE_LED[p], duty)
            self.seq["raw"].append(ch)
            self.seq["sat"][p] = any(sat)
            self._reading("test", PHASE_LED[p], PHASES[p], ch, sat, duty)
            if p + 1 < len(PHASES):
                self.seq["phase"] = p + 1
                self.seq["t"] = now
                self.led = PHASE_LED[p + 1]
            else:
                self._finish_sequence(now)

        if self.cycle and now - self.cycle_t >= CYCLE_MS:
            self._cycle_step(now)

        if self.stream and self.seq is None and now - self.stream_t >= STREAM_MS:
            self.stream_t = now
            self._reading("stream", self.led)

        if self.auto and self.seq is None and now - self.auto_t >= AUTO_MS:
            self.auto_t = now
            self._start_sample(now)

        if self._state_dict() != self.last_state:
            self._state()
