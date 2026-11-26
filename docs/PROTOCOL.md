# Serial protocol: bacteria sensor firmware ↔ bench test console

> **Status: protocol version 6.** Both sides implement it. Version 2 replaced the single-sequence
> blank with a calibration. Version 3 made the calibration cover every gain and duty step
> (`calpt` message, new `cal` summary, `k` command). Version 4 replaced the amber-only retest
> with a confirmation sweep at other settings (`confirm` state, `run`/`runs`/`pass`, `votes`),
> added `rise_blue`/`rise_amber` to `test` and raised the line limit to 1536 bytes. Version 5
> made detection use channel ratios (new `why` fields, `calpt` `min` became `min_pct`), made the
> sweep change only the LED duty, renamed the vote / reason `amber_only` to `pc_only`, added
> the reason `low_reflection` and counts readings from 75 % of `fs` as saturated. Version 6
> decides `cyano` from `chl_amber` alone (`pc_amber_min` removed, `pc_only` vote / reason
> removed), added `spread_blue`/`spread_amber` to `test`, `move_blue`/`move_amber` to `detect`
> and the reason `moving`, and counts `clear` and `algae` votes together as "no cyanobacteria".
> Rules for changes:
> 1. Edit this file first, then update the firmware and the GUI.
> 2. If an older GUI or firmware would misread the new version, increase `proto` in `hello`.
> 3. Adding a new optional field does not need a version bump (receivers ignore unknown fields).

This protocol is for **bench testing only**. It lives in the firmware's bench layer, not in the
portable sensor module, and it does not go on the boat (see `docs/PLAN.md`, section 5).

## 1. Transport

- USB serial, **115200 baud, 8N1**.
- Text only, ASCII. Receivers decode bytes leniently (invalid bytes become `?` or U+FFFD),
  because the ESP8266 prints boot noise at 74880 baud that arrives as garbage.
- Every message is **one line**, ending with `\n`. A `\r` before `\n` is allowed and ignored.
- Maximum line length: **1536 bytes** from the firmware, **32 bytes** for commands to the
  firmware. Longer lines may be dropped. The receiver logs a warning (GUI) or answers
  with `error` `line_too_long` (firmware).

## 2. Firmware → PC

### 2.1 General rules

- A line starting with `{` is a JSON object with a string field `t` (message type).
- Any other line is free text (boot noise, help text, I2C scan output). The GUI shows it in
  the log unchanged.
- The firmware builds each JSON line completely in a buffer and writes it in one go. Nothing
  else is ever printed in the middle of a JSON line.
- Receivers **ignore unknown fields**. An unknown `t` is shown in the log and otherwise ignored.
- Numbers are integers unless stated otherwise. Difference values can be negative.
- Booleans are JSON `true`/`false`.

### 2.2 Channel order

Every channel array uses this order (10 values):

| Index | Name | Centre wavelength | Typical role |
|---|---|---|---|
| 0 | F1 | 415 nm | |
| 1 | F2 | 445 nm | |
| 2 | F3 | 480 nm | reflected blue LED light (denominator of the blue ratio) |
| 3 | F4 | 515 nm | |
| 4 | F5 | 555 nm | |
| 5 | F6 | 590 nm | reflected amber LED light (denominator of the amber ratios) |
| 6 | F7 | 630 nm | phycocyanin fluorescence (~650 nm) |
| 7 | F8 | 680 nm | chlorophyll-a fluorescence (~680 nm) |
| 8 | CLEAR | unfiltered | |
| 9 | NIR | about 910 nm | |

The "typical role" column is background for people reading the data. The GUI does not use it.

### 2.3 `hello`: sent at boot and on `v`

```json
{"t":"hello","fw":"sensor-test","fw_ver":"0.7.0","proto":6,"board":"d1_mini"}
```

| Field | Meaning |
|---|---|
| `fw` | Firmware name |
| `fw_ver` | Firmware version string |
| `proto` | Protocol version. The GUI warns if it does not match what it supports |
| `board` | Board identifier, for display only (`"d1_mini"`, later `"nano_esp32"`) |

A `state` message always follows `hello`. If a calibration is stored, a `cal` summary with
`src:"stored"` follows the `state` (section 2.9). The per-setting values are only sent on `k`.

Opening the port resets the D1 mini, so the GUI waits for `hello` before sending commands.
If no `hello` arrives within about 3 seconds, the GUI sends `v`. This is the normal case on
the Nano ESP32, whose native USB port does not reset the board when opened.

### 2.4 `state`: sent whenever any field changes, and on request

```json
{"t":"state","led":"blue","duty":{"blue":60,"amber":40},"cycle":false,"stream":true,
 "stream_ms":200,"busy":false,"auto":false,"auto_ms":5000,"calibrating":false,"cal":true,
 "cal_match":true,"gain":"64x","atime":29,"astep":599,"fs":18000,"sensor_ok":true}
```

(Shown on two lines here for readability. On the wire it is one line.)

The firmware sends `state` after every accepted command, after `hello`, and whenever a field
changes for another reason: a cycle step, a test sequence starting or ending, the sensor
failing or recovering. The GUI sets all its buttons from the latest `state`, never from what
it sent.

| Field | Meaning |
|---|---|
| `led` | Which bank is on now: `"off"`, `"blue"` or `"amber"`. Never both |
| `duty` | Brightness setting of each bank in percent, 0 to 100 |
| `cycle` | Automatic blue → off → amber → off LED cycle running (LED check only, no readings) |
| `stream` | Continuous single readings on |
| `stream_ms` | Time between stream readings. The firmware decides it |
| `busy` | A test sequence or calibration is running, or `auto` is on. Most commands are refused (section 3.5) |
| `auto` | Test sequence repeats automatically (`T` command) |
| `auto_ms` | Time from the start of one automatic sequence to the next |
| `calibrating` | A calibration (`z`) is running. `busy` is also `true` |
| `cal` | A clean-water calibration with at least one usable point per LED is stored (in flash, survives a reset) |
| `cal_match` | `cal` is true **and** it has usable points for the current gain with both current duties (section 2.8). Only then can detection use it |
| `gain` | AS7341 gain as text, e.g. `"0.5x"`, `"64x"`, `"512x"` |
| `atime`, `astep` | AS7341 integration settings |
| `fs` | Full-scale count for the current settings: `min((atime+1)*(astep+1), 65535)` |
| `sensor_ok` | `false` if the AS7341 was not found or stopped responding |

### 2.5 `reading`: one set of channel values

```json
{"t":"reading","seq":152,"ms":48211,"src":"stream","led":"blue","duty":60,"gain":"64x",
 "fs":18000,"sat":[0,0,1,0,0,0,0,0,1,0],"ch":[4120,2210,18000,2950,1800,9345,3001,6230,18000,1022]}
```

| Field | Meaning |
|---|---|
| `seq` | Counter that goes up by 1 per reading. Lets the GUI spot lost lines |
| `ms` | Firmware uptime in ms when the reading finished |
| `src` | Why it was taken: `"single"` (`r`), `"stream"` or `"test"` |
| `phase` | Only when `src` is `"test"`: `"dark1"`, `"blue"`, `"dark2"` or `"amber"` |
| `led` | Which bank was on during the reading |
| `duty` | Brightness of that bank in percent (0 when `led` is `"off"`) |
| `gain`, `fs` | Settings used for this reading |
| `sat` | 10 values, `1` where that channel is saturated, else `0`. The GUI marks those bars (outline + badge) |
| `ch` | 10 raw counts in the order from section 2.2, each 0 to `fs` |

The firmware decides what counts as saturated: every count ≥ 75 % of `fs`. The AS7341 stops
being linear before its digital full scale (on the bench a reading of 14920 of 18000 at 512x
was about 35 % too low with no channel at `fs`). The firmware may also use the sensor's analog
saturation flag later. The GUI never works this out itself.

During a test sequence or calibration run, each phase sends one `reading` (the averaged value
if the firmware takes several samples per phase).

### 2.6 `test`: result of one test sequence

Sent once after every dark → blue → dark → amber sequence finishes: one per run of a sample
test (`t`, `T`; the first test plus any confirmation sweep, section 2.7) and one per calibration
run (`z`). An aborted sequence sends no `test`.

```json
{"t":"test","seq":7,"ms":52011,"kind":"sample","run":1,"runs":9,"pass":0,"gain":"64x",
 "fs":18000,"duty":{"blue":60,"amber":40},"n":4,"sat":false,
 "dark1":[...10],"blue":[...10],"dark2":[...10],"amber":[...10],
 "diff_blue":[...10],"diff_amber":[...10],"net_blue":[...10],"net_amber":[...10],
 "rise_blue":[...10],"rise_amber":[...10]}
```

| Field | Meaning |
|---|---|
| `seq` | Counter of test sequences since boot |
| `ms` | Firmware uptime in ms when the sequence finished |
| `kind` | `"sample"` (from `t` or `T`) or `"cal"` (one run of a calibration, from `z`) |
| `run`, `runs` | For `"sample"`: which run of this test (1 = the first test at the user's settings) and how many are planned. `runs` is 1 until a confirmation sweep starts, then 1 + the sweep's runs. For `"cal"`: see below |
| `pass` | Only for `"sample"`: 0 = first test at the user's settings, 1, 2 … = pass of the confirmation sweep |
| `step`, `steps` | Only for `"cal"`: which gain/duty step of the calibration grid this is (1 … `steps`). Steps can be skipped (section 2.8), so `step` may jump |
| `run`, `runs` | Only for `"cal"`: which run of this step (1 … `runs`) |
| `pct` | Only for `"cal"`: how far the whole calibration is, 0 to 100. For a progress bar |
| `gain`, `fs`, `duty` | Settings used for this sequence (a sweep run keeps the gain and uses its own duty for both LEDs) |
| `n` | Samples averaged per phase |
| `sat` | `true` if any channel saturated in any phase |
| `dark1`, `blue`, `dark2`, `amber` | Raw counts per phase |
| `diff_blue`, `diff_amber` | `blue - dark1` and `amber - dark2`, signed |
| `net_blue`, `net_amber` | Only for `"sample"` when the calibration has usable points for this sequence's settings: the diff minus the calibration's mean diff, signed. Diagnostic only: the decision uses ratios (section 2.7) |
| `rise_blue`, `rise_amber` | Only for `"sample"`: last minus first of the `n` samples of the blue / amber phase, per channel, signed. Reflected or scattered light stays flat; the fluorescence of live cells changes in the first second of light (fluorescence induction), so a rise in F8 that F3 does not show points to live cells. Diagnostic only, not used by the rule |
| `spread_blue`, `spread_amber` | Only for `"sample"`: largest minus smallest of the `n` samples of the blue / amber phase, per channel. A still sample changes its reflected light (F3, F6) by a few percent; moving water or bubbles by 15 % to over 100 %. Used for the `moving` check (section 2.7) |

All the numbers are worked out by the firmware. The GUI only shows them.

### 2.7 `detect`: the firmware's detection decision

The aim is to find **cyanobacteria**. Other algae are reported for information only.

```json
{"t":"detect","test_seq":19,"state":"cyano","label":"Cyanobacteria likely",
 "why":{"chl_amber":231,"chl_amber_min":100,"chl_blue":58,"chl_blue_min":40,"pc_amber":34,
 "refl_blue":70,"refl_amber":80,"move_blue":0,"move_amber":2,"cal":true,"run":9,"runs":9,
 "pass":2,"gain":"128x","duty_blue":30,"duty_amber":30,"run_state":"cyano"},
 "votes":{"clear":0,"algae":0,"cyano":9,"near":0,"invalid":0}}
```

| Field | Meaning |
|---|---|
| `test_seq` | `seq` of the `test` message this decision is based on |
| `state` | `"clear"`, `"algae"`, `"cyano"`, `"confirm"` or `"uncertain"` (see below) |
| `label` | Short text the GUI shows in the banner |
| `why` | Optional object of name → number, boolean or string. The GUI shows these as text and does not interpret them. Currently: the signals of this run (below, only when `cal` is `true`), `run`/`runs`/`pass` and the settings of this run, `run_state` (+ `run_reason`) = what this run alone said, `reason` = why the reported `state` is uncertain |
| `votes` | How many runs of this test so far said `clear`, `algae`, `cyano`, `near` (too close to the cyanobacteria threshold) or `invalid` (saturated, no calibration point, low reflection, moving). Sample tests only |

**Signals.** Each signal is a fluorescence channel divided by the channel that sees the LED's
own reflected light, as a rise in percent over the same ratio in clean water at the same
calibration point. Reflection, scatter, water level, gain and duty change both channels
together and cancel; fluorescence only raises the fluorescence channel.

| `why` field | Ratio | Use |
|---|---|---|
| `chl_amber` | F8 / F6 under amber | Chlorophyll excited through phycocyanin. **The only signal that decides `cyano`** |
| `chl_blue` | F8 / F3 under blue | Chlorophyll excited by blue, strong in green algae. Gives `algae` (information only) |
| `pc_amber` | F7 / F6 under amber | Phycocyanin band. Reported only: it stops growing at high concentration and jumps with moving water |
| `chl_amber_min`, `chl_blue_min` | | Threshold in percent: a configured minimum (100 / 40), or more where the clean-water ratio is noisy (few counts) |
| `refl_blue`, `refl_amber` | F3, F6 | Light the sample sends back, percent of clean water. Below 25 %: `uncertain`/`low_reflection` |
| `move_blue`, `move_amber` | F3, F6 | `spread` of that channel within the phase, percent of its level. Above 15 %: `uncertain`/`moving` |

| `state` | Meaning |
|---|---|
| `cyano` | `chl_amber` above its threshold: cyanobacteria likely, whatever else is in the water |
| `algae` | No cyanobacteria signal; `chl_blue` above its threshold (other algae, information only) |
| `clear` | No cyanobacteria signal and no other algae signal |
| `confirm` | **Not a final answer.** The first test said `cyano` or `uncertain`, so the firmware repeats the test at other LED duties by itself (the confirmation sweep below). More `test` + `detect` pairs follow |
| `uncertain` | Saturation, not calibrated, no usable calibration point, too little light back (`low_reflection`), water moving during the test (`moving`), `chl_amber` within 10 % of its threshold (`near_threshold`), the runs disagree (`inconsistent`) or too few runs gave an answer (`few_valid`). `why.reason` says which |

**Confirmation sweep.** If the first test (at the user's settings) says `cyano` or `uncertain`
and a calibration is stored, the firmware tests the same sample again **at the same gain** with
both LEDs at 30, 50, 70 and 100 % duty (those with usable calibration points at that gain).
Only the LED power changes: gain scales the readings the same way, but more light is a real
change for the sample. A second pass runs the same duties in reverse order, so a sample that
changes over time (light history, settling) shows up as a difference between the passes. Every
run gives a `test` and a `detect` with state `confirm`, except the last, whose `detect` carries
the final answer from the votes of all runs (first test included). The question is
cyanobacteria or not, so `clear` and `algae` votes count together: at least 50 % of the runs
must give an answer (not `invalid`) and at least 67 % of those must agree (cyano, no
cyanobacteria, or near), otherwise `uncertain`. No-cyanobacteria answers are reported as
`algae` if more runs said `algae` than `clear`. There is no sweep after `clear`, `algae`,
`not_calibrated` or `low_reflection`. A whole test with sweep takes 9 sequences, roughly 17 s.

Detection is only ever based on complete sample test sequences (dark and both LEDs).
Single and stream readings never produce a `detect`. The firmware sends exactly one `detect`
after every `test` of kind `"sample"`, and none after `"cal"`. The exact rule, the sweep
settings and the thresholds are the firmware's business and are expected to change after
testing. The `why` fields shown here are an example only.

The GUI shows "no data" until the first `detect`.

### 2.8 Calibration grid and `calpt`: one calibrated setting

A calibration (`z`) measures clean water at **every gain** (11 steps, `0.5x` … `512x`) and
**every duty from 10 % to 100 % in steps of 10** (10 steps). Blue and amber are independent
(they are never on together), so one test sequence with both duties at the same step
calibrates one blue point and one amber point. The grid has 11 × 10 = 110 steps, each run
`runs` times. Steps are skipped when the result is already known: if both LEDs saturate at a
duty, every higher duty at that gain is marked saturated without measuring. A step also stops
after its first run if both LEDs saturate in it.

During a calibration one `calpt` per LED follows the last `test` of each measured step. `k` sends
all measured points again. Skipped points have no `calpt`; they only appear (as `s`) in the
status grid of the `cal` summary.

```json
{"t":"calpt","led":"blue","gain":"64x","duty":50,"status":"ok","min_pct":40,
 "blank":[...10],"sd":[...10]}
```

| Field | Meaning |
|---|---|
| `led` | `"blue"` or `"amber"` |
| `gain`, `duty` | The setting of this point |
| `status` | `"ok"` (usable), `"saturated"`, `"ambient_light"` (dark Clear too bright), `"weak"` (hardly any LED light seen: F3 for blue, F6 for amber), `"unstable"` (runs too different), `"none"` (not measured) |
| `min_pct` | Threshold of the F8 ratio at this point in percent: `chl_blue_min` for blue, `chl_amber_min` for amber. Only when `status` is `"ok"` |
| `blank` | Mean diff per channel with clean water (light that leaks or reflects into each channel) |
| `sd` | Run-to-run standard deviation per channel (noise) |

**Using the grid.** A sample test uses the blue point at (gain, blue duty) and the amber point
at (gain, amber duty). A duty between two steps (e.g. 55 %) uses the two neighbouring points:
`blank` is interpolated linearly and the larger `sd` is used. Below 10 % there is no point. Both
points (or both neighbours) must be `"ok"`, otherwise the test is `uncertain` with reason
`no_cal_point`.

### 2.9 `cal`: calibration summary

Sent when a calibration finishes (`src:"run"`), after `hello` + `state` when one is stored
(`src:"stored"`), and at the end of `k`. An aborted calibration sends no `cal`.

```json
{"t":"cal","src":"run","ok":true,"reason":"","label":"Calibration passed: 186 of 220 points usable",
 "saved":true,"runs":5,"fs":18000,"gains":["0.5x",...11],"duties":[10,20,...,100],
 "usable":{"blue":95,"amber":91},
 "blue":["wwwwoooooo",...11],"amber":["wwwooooooo",...11]}
```

| Field | Meaning |
|---|---|
| `src` | `"run"`: a calibration just finished. `"stored"`: the calibration in flash |
| `ok` | At least one usable point for each LED. A failed calibration does **not** replace the stored one |
| `reason` | Empty when `ok`. Otherwise the most common problem: `"ambient_light"`, `"led_not_seen"`, `"saturated"`, `"unstable"` |
| `label` | Short text for people: what happened and what to do |
| `saved` | Written to flash |
| `runs`, `fs` | Runs per step, full scale the grid is valid for |
| `gains`, `duties` | Row and column names of the grid |
| `usable` | Number of `"ok"` points per LED (out of 110 each) |
| `blue`, `amber` | Status grid, one string per gain (same order as `gains`), one letter per duty step: `o` ok, `s` saturated, `a` ambient light, `w` weak, `u` unstable, `-` not measured |

### 2.10 `error`

```json
{"t":"error","code":"unknown_command","msg":"x"}
```

| Code | When |
|---|---|
| `unknown_command` | Command not recognised. `msg` holds the command text |
| `bad_argument` | Argument missing or out of range, e.g. `pb150` |
| `busy` | Command refused because a test sequence is running or `auto` is on |
| `no_active_bank` | `+` or `-` while both banks are off |
| `line_too_long` | Command line longer than 32 bytes |
| `sensor_missing` | A reading was requested but the AS7341 is not available |
| `sensor_timeout` | The AS7341 did not finish a reading in time. `sensor_ok` becomes `false` |

A refused command changes nothing. The firmware escapes `"` and `\` in `msg`, and replaces any
other non-printable character with `?`. The GUI shows errors in the log and may highlight them.

## 3. PC → firmware commands

### 3.1 Input rules

- The GUI sends every command as text ending in `\n`.
- The firmware treats `\n` and `\r` as end of line. Empty lines are ignored silently.
- **Single-letter commands run as soon as the character arrives**, as long as nothing is
  waiting in the line buffer. The letter is not stored. This keeps a plain serial monitor
  usable without pressing Enter: typing `b` then `m` runs both. The GUI's `b\n` runs `b`, and
  the `\n` then ends an empty line, which is ignored.
- **Multi-character commands start with a letter that is not a single-letter command**
  (currently only `p`). That letter starts the line buffer, and everything up to the line end
  is stored. They run when the line ends.
- Any other character that arrives with an empty buffer also starts the buffer, so the line
  ends up as `unknown_command`.
- Spaces are not allowed inside commands. A space with an empty buffer is skipped.
- Every accepted command is answered with a `state` message, or a `reading`, `test` or free text
  where stated. Refused or unknown commands are answered with one `error`.

### 3.2 LEDs

| Command | Action |
|---|---|
| `b` | Blue bank on, amber off. Stops `cycle` |
| `a` | Amber bank on, blue off. Stops `cycle` |
| `o` | Both banks off. Stops `cycle` |
| `c` | Start or stop the LED cycle. Stopping turns both banks off |
| `+` / `-` | Duty of the bank that is on, up or down 10 percentage points (clamped to 0 to 100). `error` `no_active_bank` if both are off |
| `pb<0-100>` | Set blue duty directly, e.g. `pb60`. Takes effect at once if blue is on |
| `pa<0-100>` | Set amber duty directly, e.g. `pa40` |

### 3.3 Sensor

| Command | Action |
|---|---|
| `r` | One reading with the current LEDs (`reading` with `src:"single"`). No `state` |
| `m` | Stream on or off |
| `g` / `G` | Gain down / up one step |
| `s` | I2C scan (free text), then retries the AS7341 if it is missing, then `state` |

### 3.4 Test sequence and detection

| Command | Action |
|---|---|
| `t` | Run one test (dark, blue, dark, amber). Sends a `reading` per phase, then `test`, then `detect`. If the result is `confirm`, the confirmation sweep follows by itself (section 2.7) |
| `T` | Automatic tests on or off. When turned off, the running test (including its sweep) still finishes |
| `x` | Abort: stops the running test or calibration at once (no `test`, `detect` or `cal`) and turns `auto` off |
| `z` | Calibrate with clean water in the box over the whole gain/duty grid (section 2.8). Takes about 15 to 20 minutes. Sends `reading`s and a `test` with `kind:"cal"` per run, two `calpt` per step, then `cal`. No `detect`. Afterwards the gain is set back to what it was |
| `Z` | Forget the stored calibration (also erases it from flash) |
| `k` | Send the stored calibration: every measured `calpt` (up to 220 lines, paced so other messages still get through, about 5 s), then `cal` with `src:"stored"`. Not while busy |

Starting a test or calibration (`t`, `T`, `z`) turns off `stream` and `cycle`. While it runs,
the firmware controls the LEDs. After it ends or is aborted, both banks are off. `stream` and
`cycle` stay off.

The calibration is stored in flash (a file in the board's flash filesystem) and loaded at boot.
Because it covers every gain and duty step, gain and duties can be changed freely afterwards.

### 3.5 Commands while busy

While `busy` is `true`, only `?`, `v`, `x` and `T` are accepted. Every other command is
answered with `error` `busy` and changes nothing.

### 3.6 Other

| Command | Action |
|---|---|
| `?` | Help text (free text), followed by `state` |
| `v` | Send `hello` (and `state`) again |

## 4. Rates and limits

- One full AS7341 reading takes two integrations (the sensor reads its channels in two
  halves), about 2 × 50 ms at the default `atime`/`astep`, plus a few ms overhead. So streaming
  can reach about **5 readings per second**. The firmware sets the rate and reports it in
  `stream_ms`.
- A test sequence takes about 4 × (LED settle time + `n` readings). With `n` = 4 that is
  roughly 2 seconds. With a confirmation sweep a `t` takes up to 9 × that, about 17 s. A calibration
  takes up to 110 steps × `runs` × that: about 17 minutes with 5 runs, less when steps are skipped.
- At 115200 baud the link carries about 11 kB/s. A `reading` line is about 200 bytes, so 5 Hz
  uses under 10 %. A `test` line is up to about 1000 bytes, a `cal` line about 500, a `calpt`
  line about 200.

## 5. Example session

```
→ (GUI opens port, board resets)
← ets Jan  8 2013,rst cause:2, boot mode:(3,6)          (boot noise, goes to log)
← {"t":"hello","fw":"sensor-test","fw_ver":"0.7.0","proto":6,"board":"d1_mini"}
← {"t":"state","led":"off","duty":{"blue":50,"amber":50},"cycle":false,"stream":false,"stream_ms":200,"busy":false,"auto":false,"auto_ms":5000,"calibrating":false,"cal":false,"cal_match":false,"gain":"64x","atime":29,"astep":599,"fs":18000,"sensor_ok":true}
→ b
← {"t":"state","led":"blue",...}
→ m
← {"t":"state",...,"stream":true,...}
← {"t":"reading","seq":1,"ms":5120,"src":"stream","led":"blue",...}
← {"t":"reading","seq":2,"ms":5320,"src":"stream","led":"blue",...}
→ t
← {"t":"state","led":"off",...,"stream":false,"busy":true,...}
← {"t":"reading","seq":3,...,"src":"test","phase":"dark1",...}
← ... blue, dark2, amber ...
← {"t":"test","seq":1,"kind":"sample","run":1,"runs":1,"pass":0,...,"diff_blue":[...],"diff_amber":[...]}
← {"t":"detect","test_seq":1,"state":"uncertain","label":"Uncertain: not calibrated","why":{...}}
← {"t":"state","led":"off",...,"busy":false,...}
→ z                                                      (clean water in the box)
← {"t":"state",...,"busy":true,"calibrating":true,...}
← {"t":"reading",...,"phase":"dark1",...}  ... blue, dark2, amber ...
← {"t":"test","kind":"cal","step":1,"steps":110,"run":1,"runs":5,"pct":0,"gain":"0.5x","duty":{"blue":10,"amber":10},...}
← ... 4 more runs ...
← {"t":"calpt","led":"blue","gain":"0.5x","duty":10,"status":"weak",...}
← {"t":"calpt","led":"amber","gain":"0.5x","duty":10,"status":"weak",...}
← ... every gain and duty step ...
← {"t":"cal","src":"run","ok":true,"reason":"","label":"Calibration passed: 186 of 220 points usable",...}
← {"t":"state",...,"busy":false,"calibrating":false,"cal":true,"cal_match":true,...}
→ pb150
← {"t":"error","code":"bad_argument","msg":"pb150"}
```

## 6. Open points

- **Guided calibration (later).** The GUI currently only asks the user to put the sensor in
  clean water before sending `z`. A step-by-step guide may come later; it should not need new
  firmware messages.
- **Confirmation sweep settings** (duties, passes, vote limits): first guesses, to be tuned
  from the bench logs.
- Detection thresholds (percent per ratio) come from four bench sessions (25-27 Nov 2026):
  spirulina, chlorella, both mixed, clean water (still and shaken), milky water, an aluminium
  sheet and dry powder. Live bloom water has not been tested.
- Whether a direct gain command (e.g. `pg64`) and integration-time commands are worth adding.
- Whether `+`/`-` are still useful once the GUI has sliders.
- Nano ESP32: expected change is only `board` in `hello`.
