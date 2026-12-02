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
│  src/main.cpp  (Arduino glue only: Serial ↔ bench app)                          │
│       │                                                                         │
│       ▼                                                                         │
│  lib/bench_link/  ───────▶  lib/BacteriaSensor/src/internal/  ◀── PORTABLE      │
│  commands, JSON,            measurement state machine, averaging,               │
│  cycle, stream, auto        dark subtraction, calibration, detection, sweep     │
│  (BENCH ONLY)               │                                                   │
│                             ▼  bs_hw.h (interface, C)                           │
│                        internal/bs_hw_arduino.cpp  ◀── thin hardware layer      │
│                        PWM pins, AS7341 driver, millis()                        │
│  (boat: its main.cpp ──▶ BacteriaSensor.h, the easy interface on top)           │
└──────────────────────────────────────┬──────────────────────────────────────────┘
                                       │ USB serial 115200, JSON lines / text commands
                                       ▼
                          PC: gui/ (PySide6 test console)
```

On the boat, `src/main.cpp` and `lib/bench_link/` are replaced by the boat's own main loop,
which includes only `BacteriaSensor.h` (pins at the top, `bacteria_begin / update /
start_test / get_result`) and logs the result with GPS position. The `lib/BacteriaSensor/`
folder is self-contained and is handed over as a zip.

The GUI must not depend on which board is connected. When the firmware moves from the
Wemos D1 mini to the Nano ESP32, only the pin settings in `BacteriaSensor.h` (and `board` in
`hello`) change.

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
- **Caveat found in testing (Nov 2026).** Spirulina powder gave a signal under amber only.
  Literature: blue light gives cyanobacteria up to ~10× less chlorophyll fluorescence than
  green algae (most of their chlorophyll sits in photosystem I, which barely fluoresces, and
  their PSII antenna is the phycobilisome, which blue light hardly excites). So "chlorophyll
  under blue" is weak for exactly the organism we want to find, and amber-only is not always a
  reflection. In intact cyanobacteria, amber light also reaches chlorophyll through phycocyanin
  and shows up at 680 nm (F8 under amber). Turbidity is the other candidate: powder scatters
  more amber light into F7 than clean water does, and the calibration only covers clean water.
- **Bench log of 25 Nov 2026 (`gui/logs/log_261125_232725.txt`).** About 6 % of the reflected
  blue light (F3) shows up in F8, and the amber LED leaks into F7. Subtracting a blank in counts
  left every change of reflection in the signal: an aluminium sheet and dry powder came out
  "cyano", water of another fill "amber only" against an older calibration, and spirulina
  "inconsistent" because a fixed 30-count threshold was crossed at high gain × duty only.
  The ratios of a fluorescence channel to its reflected-light channel stayed the same for every
  non-fluorescent target and both water fills (F8 / F6 under amber 0.018 everywhere) and rose
  2.7× / 7.6× for spirulina low / high. Under blue, F8 / F3 hardly moved for spirulina (+6 /
  +18 %) and moved more for aluminium (+33 %): blue barely excites cyanobacteria, as the
  literature says. Gain and duty scale every channel the same way (linear), so the ratios do
  not depend on them. The rule below (protocol 5) is built on these ratios.
- **Timing (literature, Nov 2026).** The emission itself is instantaneous (nanoseconds), so no
  exposure time is needed before fluorescence appears. But how much light comes back depends on
  the cells' recent light history, on several time scales:
  - **First second of light (fluorescence induction, "Kautsky effect"):** in live cells the
    chlorophyll fluorescence rises within milliseconds and keeps changing for up to about a
    second, faster with more light. One phase here is ~20 ms settle + 4 × ~100 ms readings,
    so the 4 samples sit on that curve. The firmware reports `rise_blue` / `rise_amber` (last
    minus first sample). Reflection, scatter and dissolved phycocyanin stay flat; a rise in F8
    that F3 does not show points to live cells (dried powder may show none).
  - **10–30 s:** cyanobacteria kept in the dark are in a low-fluorescence state ("state 2") and
    switch to the high one within 10–30 s of light. Several minutes of dark brings them back.
  - **Seconds to minutes:** strong blue-green light activates the orange carotenoid protein
    in cyanobacteria, which quenches the phycobilisome (phycocyanin) fluorescence. Blue comes
    before amber in every sequence, and a sweep lights the sample for ~17 s, so the amber signal
    may drop over a test.
  Consequences: fixed phase timing (already), a fixed dark wait before testing (a few minutes
  with the lid closed after changing the sample; the lab norm for dark adaptation is 10–20
  min), and a second sweep pass in reverse order so a drift over time is visible in the data
  instead of being mistaken for a duty effect. On the bench, `rise_*` only showed the amber LED
  losing 0.5–1 % of its output as it warms (same in water), no induction in the powder.

### Signal chain

1. Each phase: set LEDs, wait a settle time (about 20 ms), take `n` readings and average them.
2. `diff = lit - dark` per channel removes ambient light and sensor offset.
3. **Calibration (clean water), a grid over all settings.** Dark subtraction does not remove
   excitation light that leaks through the filters or reflects off the water and box (first
   bench tests: amber reflecting into F7 was read as phycocyanin). With clean water in the box,
   `z` (`bs_sensor.c` + `bs_cal.c`) measures **every gain (11) × every duty 10 … 100 % (10)**.
   Blue and amber are independent, so one sequence with both LEDs at the same duty gives one blue
   and one amber point: 110 steps × 5 runs, about 17 minutes. Per point it stores, per channel,
   the mean diff ("blank") and the run-to-run standard deviation (noise), and a status:
   - `saturated`: a channel saturated in a run. Higher duties at that gain are then skipped.
   - `ambient_light`: a dark Clear reading above 50 % of fs (lid open).
   - `weak`: blue F3 / amber F6 diff below 30 counts (too little light to measure anything).
   - `unstable`: noise of F8 (and F7 for amber) above both 50 counts and 10 % of its level.
   - `ok`: usable.
   The table (~9.3 kB, 16-bit values) is saved as a file in flash (LittleFS) and loaded at boot.
   A calibration passes if each LED has at least one usable point; a failed or aborted one
   reloads the previous table from flash. Gain and duties can be changed freely afterwards:
   a test uses the points for its own gain and duties (duties between steps: blank interpolated,
   larger noise used; below 10 %: no point). `net = diff - blank` is reported, not used.
   Saturated means a count ≥ 75 % of fs: the AS7341 goes non-linear before its digital full
   scale (14920 of 18000 read ~35 % low on the bench).
4. **Signals are ratio rises** (protocol 5). Each is a fluorescence channel divided by the
   channel that sees the LED's own reflected light, compared with the same ratio of the blank:
   `rise = (sample ratio / clean-water ratio − 1) × 100 %`. Reflection, scatter, water level,
   LED drift, gain and duty change both channels together and cancel out.
   - `chl_amber` = F8 / F6 under amber: chlorophyll excited through phycocyanin. **The
     cyanobacteria signal**, the only one that decides (protocol 6).
   - `chl_blue` = F8 / F3 under blue: chlorophyll excited by blue (strong in green algae).
     Information only.
   - `pc_amber` = F7 / F6 under amber: the phycocyanin band. Reported, not used: it stops
     growing at high concentration (phycocyanin absorbs its own light near 630 nm), and moving
     water makes it jump (F7 sits close to the amber LED and catches more of it at some angles).
   - `refl_blue`, `refl_amber` = F3, F6 of the sample in percent of the blank.
   - `move_blue`, `move_amber` = spread (largest − smallest) of F3, F6 within the lit phase, in
     percent of the level.
5. **Thresholds** per signal and grid point: `max(minimum, 5 × relative noise of the blank
   ratio)`, the noise of numerator and denominator added, each at least 1 count. Minimums:
   `chl_amber` 100 %, `chl_blue` 40 %. Few counts (low gain × duty) give a higher threshold
   by themselves. `chl_amber` over the bench sessions of 25-27 Nov 2026:

   | Sample | `chl_amber` |
   |---|---|
   | Clean water (still or shaken), aluminium, dry powder, milky water | −33 … +12 % |
   | Chlorella trace / high | +14 … +51 % |
   | Spirulina low … high, spirulina + chlorella mixes | +169 … +304 % |

   100 % is about 2× the highest non-cyanobacteria value and 1.7× below the lowest spirulina
   value. `chl_blue`: non-fluorescent targets up to +33 % (aluminium), milky water +20 %,
   chlorella high +72 … +93 %.
6. Decision (the aim is cyanobacteria; other algae only matter as information):
   - `uncertain` if any channel saturated, no calibration, no usable grid point, the sample
     sends back less than 25 % of the blank's light (`low_reflection`), or F3 / F6 changed by
     more than 15 % (and more than 5 counts) within its phase (`moving`: shaken water, bubbles;
     still samples stayed under 9 %, shaken water mostly 17–185 %).
   - `uncertain` (`near_threshold`) if `chl_amber` is within 10 % of its threshold.
   - `cyano` if `chl_amber` is above its threshold, whatever else is in the water.
   - else `algae` if `chl_blue` is above its threshold, else `clear`. Both mean "no
     cyanobacteria signal".
   **Known edge case (accepted):** amber also excites green-algae chlorophyll a little
   (chlorella high: +51 %). A much denser green bloom could reach 100 % and read as `cyano`.
   No guard against it on purpose: a guard (e.g. `chl_amber` ≥ `chl_blue`) would hide
   cyanobacteria in mixes dominated by green algae. On the boat one dense spot does not show
   up in all samples of an area, and the data is checked by a person.
7. **Confirmation sweep.** If the first test (at the user's settings) says `cyano` or
   `uncertain` and a calibration exists, the module repeats the test **at the same gain** with
   both LEDs at 30, 50, 70 and 100 % duty (those calibrated at that gain), then the same duties
   in reverse order (second pass): 9 sequences, about 17 s. Only the power changes: gain and
   duty scale the readings the same way (so sweeping both, as protocol 4 did, only repeated the
   same sensitivity levels), and more light is a real change for the sample. Each run is decided
   on its own (with its own grid point) and counted as a vote: clear, algae, cyano, near
   (threshold) or invalid (saturated, no point, low reflection, moving). `clear` and `algae`
   count together as "no cyanobacteria". Final answer: cyano, no cyanobacteria or near if at
   least 50 % of the runs gave an answer and at least 67 % of those agree, otherwise
   `uncertain` (`inconsistent` / `few_valid`). No sweep after `clear`, `algae`,
   `not_calibrated` or `low_reflection`. Ratios do not depend on duty, so a real signal gives
   the same answer at every duty; pass 1 vs pass 2 shows drift over time. Settings and vote
   limits: `bs_detect_default_cfg`.

The numbers above come from four bench sessions with dried commercial spirulina and chlorella
(logs in `gui/logs/`; the readings are also unit tests in `test/test_detect`).
Known limits to state in the report:

- Dried, rehydrated spirulina and chlorella are not live bloom water. Live cells may fluoresce
  more (and show fluorescence induction, which the powder did not).
- Turbidity and colour change the reflected light. The ratios cancel that to first order
  (milky water, 3× the light: all ratios within ±30 %, `chl_amber` +1 %), but a target's
  colour can still shift a ratio a little (aluminium: F8 / F3 +33 %, F7 / F6 −44 %).
- Presence / absence only, no concentration. The amber signal does not grow in proportion to
  concentration (self-absorption at high concentration).
- Detection limit: the "dirty sensor" carry-over of spirulina still gave `chl_amber` about +200 %,
  so the limit lies well below that; it has not been measured.
- The sample must be still during a test, and settle 1–2 minutes after stirring.
- One sensor. The clean-water calibration removes leakage and sets thresholds from noise; it is
  not a calibration against a reference instrument, so results are not concentrations.

Done in protocol 5: the signals are normalised by the reflected-light channel (F3 under blue,
F6 under amber).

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
void bs_compute_diffs(bs_measurement_t *m, const bs_cal_t *cal);
void bs_detect(const bs_measurement_t *m, const bs_detect_cfg_t *cfg, const bs_cal_t *cal,
               bs_detection_t *out);

/* bs_cal.h: calibration maths, pure functions, unit tested on the PC */
void bs_cal_begin(bs_cal_acc_t *acc);
void bs_cal_add(bs_cal_acc_t *acc, const bs_measurement_t *m);
bs_cal_reason_t bs_cal_finish(const bs_cal_acc_t *acc, const bs_cal_cfg_t *ccfg,
                              const bs_detect_cfg_t *dcfg, bs_cal_t *out);
```

```c
/* bs_hw.h: what the module needs from the board; one .cpp implementation per board */
void     bs_hw_led_write(bs_led_t led, uint8_t duty_pct);  /* also turns the other bank off */
bool     bs_hw_sensor_init(void);
bool     bs_hw_sensor_set_gain(uint8_t gain_index);
bool     bs_hw_sensor_start(void);
int      bs_hw_sensor_poll(uint16_t ch[10], uint8_t sat[10]);  /* 0 busy, 1 done, <0 error */
uint32_t bs_hw_millis(void);
bool     bs_hw_store_load(void *data, uint16_t len);        /* calibration file in flash */
bool     bs_hw_store_save(const void *data, uint16_t len);
```

The hardware layer adds its own read timeout, because the Adafruit library's
`checkReadingProgress()` waits forever if the sensor stops answering. Its SMUX switch still
busy-waits a few ms per half reading, which is acceptable.

## 5. Firmware plan

### Target layout

```
firmware/
  platformio.ini        envs: d1_mini (now), nano_esp32 (later), native (unit tests)
  lib/BacteriaSensor/   the boat library (zip this folder): README.md, library.json,
                        examples/boat_main.cpp
    src/BacteriaSensor.h/.c   the ONLY boat interface: settings (pins ...) + easy functions
    src/internal/       PORTABLE plain C: bs_types.h, bs_sensor.c/.h, bs_detect.c/.h,
                        bs_cal.c/.h, bs_hw.h; hardware layer bs_hw_arduino.cpp (Arduino +
                        Adafruit, ESP8266 / ESP32)
  lib/bench_link/       BENCH ONLY, plain C: line command parser (bl_parse), JSON line writer
                        (bl_json), bench app logic (bl_app: commands, busy rules, cycle, stream,
                        auto test, state change detection)
  src/main.cpp          only Arduino glue: Serial in → bl_app, bl_app out → Serial
  test/                 Unity tests, run with `pio test -e native` (needs a PC C compiler)
```

Because the bench app logic is plain C too, the whole bench firmware can be tested on the PC
with a fake hardware layer, not just the detection code.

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
4. Calibration (`z`/`Z`, saved in flash), detection rule with confirmation sweep, `detect` and `cal` messages.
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
- `cal_view.py`: the Calibration tab.
- `session_log.py`: the session log file (below).

`serial_link` and `fake_device` offer the same interface, so the window does not know which one
it is talking to.

### Layout (approved for the first version)

```
┌──────────────────────────────────────────────────────────────────────────────────────────┐
│ Port [COM5 · USB-SERIAL CH340 ▼] [⟳] [Connect]  ☐ Fake device                            │
│ ● Connected · sensor-test 0.2.0 · d1_mini · proto 1 · last message 0.2 s ago · lost 0     │
├──────────────────────┬──────────────────────────┬────────────────────────────────────────┤
│ LEDs                 │ Sensor                   │ Test & detection                       │
│ [■Blue][■Amber][Off] │ [Read once] [■Stream]    │ [Run test] [■Auto test] [Abort]        │
│ [■Cycle]             │ Gain  [−]  64x  [+]      │ [Calibrate…] [Clear calibration]       │
│ Blue  ━━━━━○━━━  60% │ [I2C scan]               │                                        │
│ Amber ━━━○━━━━━  40% │ sensor: OK · fs 18000    │ calibration: ✓ stored · busy: no       │
├──────────────────────┴──────────────────────────┴────────────────────────────────────────┤
│ Channels   #152 · stream · LED blue 60% · gain 64x · fs 18000         [☐ Log scale]       │
│ ┌──────────────────────────────────────────────────────────────────────────────────────┐ │
│ │         SAT                                                                     SAT  │ │
│ │  ██    ███    ███                  ███                                   ███        │ │
│ │  ██    ███    ███    ██     ██     ███    ██     ███         ███         ███        │ │
│ │  F1    F2     F3     F4     F5     F6     F7     F8          NIR       │ Clear      │ │
│ │ 415nm 445nm  480nm  515nm  555nm  590nm  630nm  680nm       910nm      │            │ │
│ │ 4120  2210  18000   2950   1800   9345   3001   6230         1022      │ 18000      │ │
│ └──────────────────────────────────────────────────────────────────────────────────────┘ │
├──────────────────────────────────────────────────────────────────────────────────────────┤
│ ███ CYANOBACTERIA LIKELY ███   test #7 · chl 1234 · pc 880 · ratio_pct 71 · …            │
├──────────────────────────────────────────────────────────────────────────────────────────┤
│ [Log] [Last test]                                                                        │
│ 14:02:11  ← hello  sensor-test 0.2.0                                                     │
│ 14:02:15  ✗ error busy: "b"                                                              │
│ [☐ show all JSON]                                   send: [______________] [Send]        │
└──────────────────────────────────────────────────────────────────────────────────────────┘
```

### Channel bars

- Vertical bars in wavelength order (F1 … F8, then NIR), so the panel reads like a spectrum.
  Clear sits apart after a divider. Each bar shows name, wavelength and raw count.
- **Every bar is always drawn in the colour of its channel** (fixed constants in `protocol.py`,
  from a standard wavelength-to-RGB approximation):

  | F1 415 | F2 445 | F3 480 | F4 515 | F5 555 | F6 590 | F7 630 | F8 680 | NIR 910 | Clear |
  |---|---|---|---|---|---|---|---|---|---|
  | `#6B00FF` | `#001AFF` | `#00CCFF` | `#12FF00` | `#A3FF00` | `#FFD800` | `#FF3B00` | `#E00000` | `#7A0000` | `#B4B4B4` |

- The bar panel has a fixed dark background in every theme so yellow and lime stay readable.
- Height is `value / top` with `top = fs / divisor`, `fs` from each reading. A "Top of bars"
  selector picks the divisor (fs, fs/2, fs/4, fs/8; default fs/4, because on the bench even
  maximum gain and full LEDs only reached about half of fs). A value above the top is drawn full
  height with a small white arrow (clipped), which is not the same as saturation. The log-scale
  toggle uses `log(1 + value) / log(1 + top)`. All of this changes only the display, not the data. Log scale
  matters because fluorescence in F7/F8 is small next to excitation leakage in F3/F6.
- **Saturation never changes a bar's colour.** A saturated channel (from the reading's `sat`
  array) gets a white outline, a **SAT** badge above the bar and its value in bold.
- Bars dim (stale) if stream is on and no reading has arrived for about 2 s.
- Drawn by one custom `QPainter` widget, not `QProgressBar`s (those can't be coloured reliably
  across platforms and can't do badges or log scale).

### Other behaviour
- All button states (LED, duty, cycle, stream, auto, calibration, gain, busy) follow the latest
  `state` message, never what the GUI assumes after sending. While `busy`, buttons that
  would be refused are disabled.
- The last `test` result is shown as a table of the firmware's numbers.
- The detection banner shows exactly the last `detect` (`label`, colour by `state`), plus the
  `why` values as text. "no data" before the first `detect`.
- Stale indication (display only): bars marked stale if `stream` is on and no `reading` for
  about 2 s; banner marked stale if `auto` is on and no `detect` for about 2 × `auto_ms`.
- Non-JSON lines, unknown message types and errors go to the log panel.
- A free-text command box so any command can be sent by hand.
- **Session log file.** From the moment the program starts, every line from the device (JSON
  unchanged), every command sent, connects/disconnects and user notes go to
  `gui/logs/log_YYMMDD_hhmmss.txt` (start time), one tab-separated line each:
  `pc_time  sample_label  kind  text`. The stored calibration table is read (`k`) after every
  connect, so each connection in the log starts with the full calibration; a new calibration
  writes its points as it runs. Flushed after every line.
- **Sample label buttons** (clean water, spirulina low/high, chlorella low/high): what the user
  says is in the box. Only written to the log (column 2 and a LABEL line), never sent to the
  firmware, never used for any decision. Plus a note box for free-text notes in the log.
- After connecting, wait for `hello`; send `v` after about 3 s if it does not come.

### Calibration

- **Firmware** (section 4): `z` runs the clean-water calibration grid, checks every point,
  saves the table in flash. The firmware decides whether it passed.
- **GUI (now):** a Calibrate button shows one notice ("put the sensor in clean water, close the
  lid, about 15–20 minutes"), then sends `z`. A progress bar shows the firmware's `pct` plus a
  PC-side time-left estimate. The result comes from the `cal` summary (popup + Calibration tab).
  The Calibration tab shows one gain × duty grid per LED coloured by status with each point's
  threshold, the blank and noise per channel for a clicked point, and the current settings.
  After connecting, the GUI asks for the stored table once (`k`). The status line warns when the
  current gain / duties have no usable point.
- **GUI (later):** a step-by-step guided procedure. It should need no new firmware messages.

### Maybe later

- Small history plot per channel.

### Not planned

- Keyboard shortcuts (not needed for a bench test rig).

## 7. Milestones

| # | Milestone | Done when |
|---|---|---|
| 0 | Repo set up | Git repo, `pio run` builds, venv installed, workspace opens |
| 1 | Protocol agreed | `docs/PROTOCOL.md` reviewed by the team and committed |
| 2 | Firmware restructured | New layout builds; LEDs and readings work as before, typed in the PlatformIO monitor, with JSON output |
| 3 | Firmware speaks the full protocol | All commands and messages in PROTOCOL.md, test sequence non-blocking, unit tests pass on `native` |
| 4 | GUI on fake device | All widgets work with `--fake` |
| 5 | GUI on real device | Buttons control the LEDs, bars follow the sensor, state stays in sync |
| 6 | Detection | Calibration + detection rule; spirulina, chlorella and clean water told apart in repeated bench tests (or the limits documented honestly if not) |
| 6b | Calibration | Firmware calibration grid (done, needs bench check) + guided calibration in the GUI (later) |
| 7 | Ready for the boat | `lib/BacteriaSensor/` builds for the Nano ESP32 with the boat's pins, without the bench layer |
| 8 | Optional extras | History plot (session log done) |

## 8. Testing

- Firmware logic: `pio test -e native` for detection and the command parser.
- Firmware on hardware: `pio run` to compile. The developer flashes the board, checks the
  output by hand and reports back.
- GUI: develop against `--fake`. Every feature must work there first.
- End to end: calibrate with clean water, then repeated test sequences with clean water, chlorella
  and spirulina at a few concentrations, each with its sample label set in the GUI. The session
  log files are the evidence and the data for tuning the rule.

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

- Detection thresholds (percent per ratio) and margins, from more sessions and controls
  (chlorella, blue dye, milk, several clean-water fills).
- Default `n` (samples per phase), stream rate, integration time and gain.
- Whether log scale should be the default in the GUI.
- Calibration check limits (runs, noise limits) and the sweep duties / vote limits.
- Answered by the 25 Nov log: a refill changed the reflection by ~15 %, far more than the 5
  back-to-back calibration runs show, but not the ratios. Amber-only is the normal cyanobacteria
  pattern, and F8 under amber is now the main cyanobacteria signal.
- Whether the 75 % saturation limit is right for every gain, or the AS7341 analog saturation
  flag should be read in the hardware layer instead.
- Spirulina's amber ratios rose ~16 % over 4 minutes (pigment still dissolving or cells moving
  into view). How long to stir / wait before a test.
- Whether `rise_*` (fluorescence induction) separates live cells from reflection well enough to
  be used by the rule.
- Nano ESP32: pins (custom PCB), PWM API, native USB serial. Expected to touch only the
  hardware layer.
- How the boat firmware schedules measurements (how often, while moving or stopped) and what it
  logs per measurement. Decided with the team; the module API above should cover it.
