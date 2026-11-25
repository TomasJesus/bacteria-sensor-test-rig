# Plan: bacteria sensor firmware and bench test console

> **Status: working plan, late November 2026.** Written before the new code exists. Anything
> here (structure, names, milestones) should change when real work shows a better way. When it
> changes, update this file so it stays the current picture, not a history.
> Background on the wider boat project is in `docs/PROJECT.md`.

## 1. Goal and scope

The bacteria sensor is one subsystem of the Algae Bloom Sentinel boat. This repo holds:

- `firmware/`: the sensor firmware. Its **bacteria sensor module** (measurement sequence,
  analysis, detection decision) is written to be copied unchanged into the boat's firmware
  later. Everything else in `firmware/` (serial protocol, bench commands, LED cycle, streaming)
  is a **bench test harness** around that module and stays behind.
- `gui/`: a PC test console for the bench. It shows what the firmware measures and decides,
  and replaces typing commands in a serial monitor. It does not go on the boat.

Rules that follow from this:

- All measurement logic, analysis and the detection decision run on the microcontroller, in
  the portable module. The GUI only displays and controls.
- The only link between firmware and GUI is `docs/PROTOCOL.md`. The protocol is bench-only; the
  portable module knows nothing about it.
- This is a proof of concept, not a calibrated instrument (see `docs/PROJECT.md`). Results and
  limits are reported honestly.

## 2. Architecture

```
┌────────────────────────── microcontroller (firmware/) ──────────────────────────┐
│                                                                                 │
│  src/main.cpp  (bench app: setup/loop, LED cycle, stream timer, glue)           │
│       │                     │                                                   │
│       ▼                     ▼                                                   │
│  lib/bench_link/       lib/bacteria_sensor/   ◀── PORTABLE, goes on the boat    │
│  command parser,       measurement state machine, averaging,                    │
│  JSON line writer      dark subtraction, blank, detection decision              │
│  (BENCH ONLY)               │                                                   │
│                             ▼  bs_hw.h (interface, C)                           │
│                        lib/bs_hw_arduino/  ◀── thin hardware layer, per board   │
│                        PWM pins, AS7341 driver, millis()                        │
└──────────────────────────────────────┬──────────────────────────────────────────┘
                                       │ USB serial 115200, JSON lines / text commands
                                       ▼
                          PC: gui/ (PySide6 test console)
```

On the boat, `src/main.cpp` and `lib/bench_link/` are replaced by the boat's own main loop,
which calls the same `bacteria_sensor` API and logs the result with GPS position.

The GUI must not depend on which board is connected. When the firmware moves from the
Wemos D1 mini to the Nano ESP32, only `lib/bs_hw_arduino/` (and `board` in `hello`) changes.

## 3. Technology choices

| Part | Choice | Why |
|---|---|---|
| Firmware build | PlatformIO, Arduino framework | Team knows PlatformIO; bare-metal AVR code does not carry over to ESP chips |
| Portable module | Plain C (`.c` files), no Arduino headers | Readable for the team, portable to the boat, unit-testable on the PC |
| Sensor driver | Adafruit AS7341 library, inside the hardware layer only | Works; has non-blocking `startReading()` / `checkReadingProgress()` |
| Firmware JSON | Hand-written `snprintf` line writer in `bench_link` | Output only, fixed message shapes, no extra library, plain C. Switch to ArduinoJson only if it gets messy |
| Firmware tests | PlatformIO `native` env + Unity, for `bacteria_sensor` and `bench_link` | Detection and parsing logic tested without hardware |
| GUI toolkit | PySide6 (Qt for Python) | Proper widgets, good threading, free licence |
| Serial | pyserial | Widely used, port listing shows the CH340 adapter by name |

Alternatives considered for the GUI: Tkinter (dated, awkward with streaming data), Dear PyGui
(fewer examples), browser + Web Serial (adds a second language).

## 4. Measurement and detection (firmware, portable)

### Principle (from `docs/PROJECT.md`)

- Blue 470 nm excites chlorophyll-a (all algae and cyanobacteria) → fluorescence at 680 nm, **F8**.
- Amber 593 nm excites phycocyanin (cyanobacteria only) → fluorescence around 650 nm, seen in
  **F7** (630 nm) and partly F8.
- The LEDs are never on together. One measurement is **dark1 → blue → dark2 → amber**.

### Signal chain

1. Each phase: set LEDs, wait a settle time (about 20 ms), take `n` readings and average them.
2. `diff = lit - dark` per channel removes ambient light and sensor offset.
3. **Blank subtraction.** Dark subtraction does not remove excitation light that leaks through
   the filters or scatters off the water and box. With clean water in the box, a blank
   measurement is stored (`z` on the bench) and `net = diff - blank_diff` is used from then on.
   Without a blank, `net = diff`, and detection is expected to be much less reliable.
4. Features (first guess, to be checked with test data):
   - `chl = net_blue[F8]`: chlorophyll signal.
   - `pc = net_amber[F7]`: phycocyanin signal.
   - `ratio = pc / chl`: high for cyanobacteria, low for green algae such as chlorella.
5. Decision:
   - `uncertain` if any channel saturated, the sensor failed, or a value is within a margin
     of its threshold.
   - `clear` if `chl` and `pc` are both below their minimums.
   - `cyano` if `pc` is above its minimum and `ratio` is above its minimum.
   - `algae` otherwise (chlorophyll present, phycocyanin low).

Thresholds start as placeholders and are set from spirulina vs chlorella vs clean-water tests.
Known limits to state in the report:

- Dried, dead spirulina may not fluoresce like live cells.
- Turbidity scatters excitation light, and the blank only covers the water it was taken with.
- One sensor, no calibration against a reference instrument.

Possible later step: normalise by the scatter channel (F3 under blue, F6 under amber).

### Module API (sketch, plain C)

```c
/* bs_sensor.h: portable bacteria sensor module */
void bs_init(const bs_config_t *cfg);
void bs_update(uint32_t now_ms);              /* call every loop(), never blocks for long */

bool bs_set_led(bs_led_t led);                /* manual LED control, refused while busy */
bool bs_set_duty(bs_led_t led, uint8_t pct);
bool bs_set_gain_index(int idx);

bool bs_request_reading(void);                /* one reading with the current LEDs */
bool bs_reading_ready(bs_reading_t *out);     /* true once per finished reading */

bool bs_start_sequence(bs_seq_kind_t kind);   /* SAMPLE or BLANK */
void bs_abort(void);
bool bs_busy(void);
bool bs_sequence_ready(bs_measurement_t *m, bs_detection_t *d);  /* true once per sequence */

/* bs_detect.h: pure functions, no hardware, unit tested on the PC */
void bs_compute_diffs(bs_measurement_t *m, const bs_blank_t *blank);
void bs_detect(const bs_measurement_t *m, const bs_detect_cfg_t *cfg, bs_detection_t *out);
```

```c
/* bs_hw.h: what the module needs from the board; one .cpp implementation per board */
void     bs_hw_led_write(bs_led_t led, uint8_t duty_pct);  /* also turns the other bank off */
bool     bs_hw_sensor_init(void);
bool     bs_hw_sensor_set_gain(uint8_t gain_index);
bool     bs_hw_sensor_start(void);
int      bs_hw_sensor_poll(uint16_t ch[10], uint8_t sat[10]);  /* 0 busy, 1 done, <0 error */
uint32_t bs_hw_millis(void);
```

The hardware layer adds its own read timeout, because the Adafruit library's
`checkReadingProgress()` waits forever if the sensor stops answering. Its SMUX switch still
busy-waits a few ms per half reading, which is acceptable.

## 5. Firmware plan

### Target layout

```
firmware/
  platformio.ini        envs: d1_mini (now), nano_esp32 (later), native (unit tests)
  src/main.cpp          bench app: setup(), loop(), LED cycle, stream timer, glue code
  lib/bacteria_sensor/  PORTABLE plain C: bs_types.h, bs_sensor.c/.h, bs_detect.c/.h, bs_hw.h
  lib/bs_hw_arduino/    hardware layer: bs_hw.h implemented with Arduino + Adafruit (C++),
                        board_pins.h with pins per board
  lib/bench_link/       BENCH ONLY: line command parser, JSON line writer (plain C)
  test/                 Unity tests, run with `pio test -e native`
```

### What is reused from the current sketch

The current `src/main.cpp` is a working hardware test (LEDs, PWM, AS7341 readings, gain,
test sequence). It is replaced, not extended. These parts move over:

- Pin setup, LEDs low before anything else, PWM range 1023 at 1 kHz, Wi-Fi off → hardware layer.
- AS7341 init, ATIME 29 / ASTEP 599, gain table, channel order → hardware layer.
- I2C scan → bench app.
- Dark/blue/dark/amber order and the 20 ms settle time → portable module.

### Steps

1. Hardware layer + portable module skeleton, non-blocking reading via the library's
   `startReading()` / `checkReadingProgress()`. No `delay()` in `loop()`.
2. `bench_link`: line parser (rules in PROTOCOL.md section 3.1) and JSON writer.
   `hello`, `state`, `reading`, `error`, all LED and sensor commands, streaming at about 5 Hz.
3. Test sequence as a state machine, with averaging, `test` message, abort, auto mode.
4. Blank (`z`/`Z`) and the first detection rule with placeholder thresholds, `detect` message.
5. Native unit tests for detection and the command parser.
6. Tune thresholds from test data.

## 6. GUI plan

### Modules (package `gui/sensor_console/`)

- `__main__.py`: entry point. `python -m sensor_console` for a real port,
  `python -m sensor_console --fake` for the simulated device.
- `protocol.py`: message types, channel names and wavelengths, command strings, taken from
  `docs/PROTOCOL.md`. No other logic.
- `serial_link.py`: opens the port, reads lines in a background thread, parses JSON,
  emits Qt signals. Holds a queue for outgoing commands.
- `fake_device.py`: a simulated firmware that follows PROTOCOL.md: answers commands, refuses
  them while busy, sends believable `hello`, `state`, `reading`, `test` and `detect` messages.
  Its fake readings and decisions are canned or randomised; it is not a second implementation
  of the detection rule.
- `main_window.py`: the window and widgets.

`serial_link` and `fake_device` offer the same interface, so the window does not know which one
it is talking to.

### Layout (first idea)

```
[Port ▼][Refresh][Connect]                ● connected · sensor-test 0.2.0 · d1_mini · last msg 0.1 s
┌ LEDs ──────────────────────────┐ ┌ Sensor ─────────────────────────────────────────────┐
│ [Blue] [Amber] [Off] [Cycle]   │ │ [Read once] [Stream] [Test] [Auto test] [Abort]     │
│ Blue  brightness ════○═══  60% │ │ Gain [-] 64x [+]     [Store blank] [Clear blank] ●  │
│ Amber brightness ══○═════  40% │ │                                                     │
└────────────────────────────────┘ └─────────────────────────────────────────────────────┘
F1 415 nm ▓▓▓░░░░░░░   4120        F6 590 nm ▓▓▓▓▓▓░░░░   9345
F2 445 nm ▓▓░░░░░░░░   2210        F7 630 nm ▓▓░░░░░░░░   3001
F3 480 nm ▓▓▓▓▓▓▓▓▓▓  18000 SAT    F8 680 nm ▓▓▓░░░░░░░   6230
F4 515 nm ▓▓░░░░░░░░   2950        Clear     ▓▓▓▓▓▓▓▓▓▓  18000 SAT
F5 555 nm ▓░░░░░░░░░   1800        NIR       ▓░░░░░░░░░   1022      [☐ log scale]
┌ Last test #7 ── table: dark1 / blue / dark2 / amber / diff / net per channel ──────┐
┌──────────── CYANOBACTERIA LIKELY · chl 1234 · pc 880 · ratio_pct 71 ───────────────┐
log ─────────────────────────────────────────────────────────────────────────────────
> raw non-JSON lines and errors appear here                       [send: _______ ⏎]
```

### Behaviour

- Bars fill as `value / fs`, with `fs` taken from each reading. A bar turns red where the
  reading's `sat` array says so.
- Each bar is tinted roughly by its wavelength. Clear is white or grey, NIR dark red.
- A log-scale toggle, because fluorescence in F7/F8 is small next to excitation leakage in
  F3/F6. It changes only the display, not the data.
- All button states (LED, duty, cycle, stream, auto, blank, gain, busy) follow the latest
  `state` message, never what the GUI assumes after sending. While `busy`, buttons that
  would be refused are disabled.
- The last `test` result is shown as a table of the firmware's numbers.
- The detection banner shows exactly the last `detect` (`label`, colour by `state`), plus the
  `why` values as text. "no data" before the first `detect`.
- Stale indication (display only): bars marked stale if `stream` is on and no `reading` for
  about 2 s; banner marked stale if `auto` is on and no `detect` for about 2 × `auto_ms`.
- Non-JSON lines, unknown message types and errors go to the log panel.
- A free-text command box so any command can be sent by hand.
- After connecting, wait for `hello`; send `v` after about 3 s if it does not come.

### Maybe later

- "Record CSV" button that saves every received message with a PC timestamp, as test evidence.
  This is recording, not processing.
- Small history plot per channel.

## 7. Milestones

| # | Milestone | Done when |
|---|---|---|
| 0 | Repo set up | Git repo, `pio run` builds, venv installed, workspace opens |
| 1 | Protocol agreed | `docs/PROTOCOL.md` reviewed by the team and committed |
| 2 | Firmware restructured | New layout builds; LEDs and readings work as before, typed in the PlatformIO monitor, with JSON output |
| 3 | Firmware speaks the full protocol | All commands and messages in PROTOCOL.md, test sequence non-blocking, unit tests pass on `native` |
| 4 | GUI on fake device | All widgets work with `--fake` |
| 5 | GUI on real device | Buttons control the LEDs, bars follow the sensor, state stays in sync |
| 6 | Detection | Blank + detection rule; spirulina, chlorella and clean water told apart in repeated bench tests (or the limits documented honestly if not) |
| 7 | Ready for the boat | `lib/bacteria_sensor/` builds for the Nano ESP32 with the boat's pins, without the bench layer |
| 8 | Optional extras | CSV recording, history plot |

## 8. Testing

- Firmware logic: `pio test -e native` for detection and the command parser.
- Firmware on hardware: `pio run` to compile. The developer flashes the board, checks the
  output by hand and reports back.
- GUI: develop against `--fake`. Every feature must work there first.
- End to end: blank with clean water, then repeated test sequences with clean water, chlorella
  and spirulina at a few concentrations. Record the `test` and `detect` messages as evidence.

## 9. Known pitfalls

- **Only one program can have the COM port open.** Close the GUI before uploading firmware or
  opening the PlatformIO monitor, and the other way round.
- **Opening the port resets the D1 mini** (not the Nano ESP32). The GUI waits for `hello`, or sends `v`.
- **A debug print in the middle of a JSON line breaks it.** The bench layer writes whole lines
  only. The portable module never prints.
- **The Adafruit `checkReadingProgress()` has no timeout.** The hardware layer adds one.
- **ESP8266 boot noise** at 74880 baud shows up as garbage at 115200. The GUI decodes leniently.
- **The repo path has spaces** (`Bacteria Sensor Test Rig`). Quote paths in commands. Don't add
  more spaces inside the repo.

## 10. Open questions

- Detection thresholds, margins and whether F8 under amber should count towards `pc`.
- Default `n` (samples per phase), stream rate, integration time and gain.
- Whether log scale should be the default in the GUI.
- Whether the blank should be stored in flash.
- Whether CSV recording is needed for the report.
- Nano ESP32: pins (custom PCB), PWM API, native USB serial. Expected to touch only the
  hardware layer.
- How the boat firmware schedules measurements (how often, while moving or stopped) and what it
  logs per measurement. Decided with the team; the module API above should cover it.
