# Serial protocol: bacteria sensor firmware ↔ bench test console

> **Status: draft, protocol version 1.** Neither side implements it yet, so version 1 can still
> change freely. Once both sides implement it, these rules apply:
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
- Maximum line length: **1024 bytes** from the firmware, **32 bytes** for commands to the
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
| 2 | F3 | 480 nm | blue excitation leakage / scatter |
| 3 | F4 | 515 nm | |
| 4 | F5 | 555 nm | |
| 5 | F6 | 590 nm | amber excitation leakage / scatter |
| 6 | F7 | 630 nm | phycocyanin fluorescence (~650 nm) |
| 7 | F8 | 680 nm | chlorophyll-a fluorescence (~680 nm) |
| 8 | CLEAR | unfiltered | |
| 9 | NIR | about 910 nm | |

The "typical role" column is background for people reading the data. The GUI does not use it.

### 2.3 `hello`: sent at boot and on `v`

```json
{"t":"hello","fw":"sensor-test","fw_ver":"0.2.0","proto":1,"board":"d1_mini"}
```

| Field | Meaning |
|---|---|
| `fw` | Firmware name |
| `fw_ver` | Firmware version string |
| `proto` | Protocol version. The GUI warns if it does not match what it supports |
| `board` | Board identifier, for display only (`"d1_mini"`, later `"nano_esp32"`) |

A `state` message always follows `hello`.

Opening the port resets the D1 mini, so the GUI waits for `hello` before sending commands.
If no `hello` arrives within about 3 seconds, the GUI sends `v`. This is the normal case on
the Nano ESP32, whose native USB port does not reset the board when opened.

### 2.4 `state`: sent whenever any field changes, and on request

```json
{"t":"state","led":"blue","duty":{"blue":60,"amber":40},"cycle":false,"stream":true,
 "stream_ms":200,"busy":false,"auto":false,"auto_ms":5000,"blank":false,
 "gain":"64x","atime":29,"astep":599,"fs":18000,"sensor_ok":true}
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
| `busy` | A test sequence is running, or `auto` is on. Most commands are refused (section 3.5) |
| `auto` | Test sequence repeats automatically (`T` command) |
| `auto_ms` | Time from the start of one automatic sequence to the next |
| `blank` | A clean-water blank is stored and subtracted (`z` command) |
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

The firmware decides what counts as saturated: at least every count ≥ `fs`, and it may also
use the sensor's analog saturation flag. The GUI never works this out itself.

During a test sequence, each phase sends one `reading` (the averaged value if the firmware
takes several samples per phase).

### 2.6 `test`: result of one test sequence

Sent once after a dark → blue → dark → amber sequence finishes (from `t`, `T` or `z`). An
aborted sequence sends no `test`.

```json
{"t":"test","seq":7,"ms":52011,"kind":"sample","gain":"64x","fs":18000,
 "duty":{"blue":60,"amber":40},"n":4,"sat":false,
 "dark1":[...10],"blue":[...10],"dark2":[...10],"amber":[...10],
 "diff_blue":[...10],"diff_amber":[...10],"net_blue":[...10],"net_amber":[...10]}
```

| Field | Meaning |
|---|---|
| `seq` | Counter of test sequences since boot |
| `ms` | Firmware uptime in ms when the sequence finished |
| `kind` | `"sample"` (from `t` or `T`) or `"blank"` (from `z`, stored as the new blank) |
| `gain`, `fs`, `duty` | Settings used for the whole sequence |
| `n` | Samples averaged per phase |
| `sat` | `true` if any channel saturated in any phase |
| `dark1`, `blue`, `dark2`, `amber` | Raw counts per phase |
| `diff_blue`, `diff_amber` | `blue - dark1` and `amber - dark2`, signed |
| `net_blue`, `net_amber` | Only when a blank is stored and `kind` is `"sample"`: the diff minus the blank's diff, signed |

All the numbers are worked out by the firmware. The GUI only shows them.

### 2.7 `detect`: the firmware's detection decision

```json
{"t":"detect","test_seq":7,"state":"cyano","label":"Cyanobacteria likely",
 "why":{"chl":1234,"pc":880,"ratio_pct":71,"chl_min":300,"pc_min":400,"ratio_min_pct":40}}
```

| Field | Meaning |
|---|---|
| `test_seq` | `seq` of the `test` message this decision is based on |
| `state` | `"clear"`, `"algae"`, `"cyano"` or `"uncertain"` (see below) |
| `label` | Short text the GUI shows in the banner |
| `why` | Optional object of name → number or string. The GUI shows these as text and does not interpret them |

| `state` | Meaning |
|---|---|
| `clear` | No fluorescence signal above the thresholds |
| `algae` | Chlorophyll signal present, phycocyanin signal low: algae, but not clearly cyanobacteria |
| `cyano` | Phycocyanin signal present relative to chlorophyll: cyanobacteria likely |
| `uncertain` | Saturation, a sensor error, or values too close to a threshold to decide |

Detection is only ever based on a complete sample test sequence (dark and both LEDs).
Single and stream readings never produce a `detect`. The firmware sends exactly one `detect`
after every completed `test` of kind `"sample"`. The exact rule and thresholds are the
firmware's business and are expected to change after testing. The `why` fields shown here
are an example only.

The GUI shows "no data" until the first `detect`.

### 2.8 `error`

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
| `t` | Run one test sequence (dark, blue, dark, amber). Sends a `reading` per phase, then `test`, then `detect` |
| `T` | Automatic test sequences on or off. When turned off, the running sequence still finishes |
| `x` | Abort: stops the running sequence at once (no `test`, no `detect`) and turns `auto` off |
| `z` | Run one test sequence with clean water in the box and store it as the blank. Sends `test` with `kind:"blank"`, no `detect` |
| `Z` | Forget the stored blank |

Starting a sequence (`t`, `T`, `z`) turns off `stream` and `cycle`. While it runs, the
firmware controls the LEDs. After it ends or is aborted, both banks are off. `stream` and
`cycle` stay off.

The blank is kept in RAM only and is lost on reset.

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
  roughly 2 seconds. `auto_ms` must be longer than that.
- At 115200 baud the link carries about 11 kB/s. A `reading` line is about 200 bytes, so 5 Hz
  uses under 10 %. A `test` line is up to about 800 bytes.

## 5. Example session

```
→ (GUI opens port, board resets)
← ets Jan  8 2013,rst cause:2, boot mode:(3,6)          (boot noise, goes to log)
← {"t":"hello","fw":"sensor-test","fw_ver":"0.2.0","proto":1,"board":"d1_mini"}
← {"t":"state","led":"off","duty":{"blue":50,"amber":50},"cycle":false,"stream":false,"stream_ms":200,"busy":false,"auto":false,"auto_ms":5000,"blank":false,"gain":"64x","atime":29,"astep":599,"fs":18000,"sensor_ok":true}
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
← {"t":"test","seq":1,"kind":"sample",...,"diff_blue":[...],"diff_amber":[...]}
← {"t":"detect","test_seq":1,"state":"clear","label":"No algae signal","why":{...}}
← {"t":"state","led":"off",...,"busy":false,...}
→ pb150
← {"t":"error","code":"bad_argument","msg":"pb150"}
```

## 6. Open points

- **Calibration mode (planned, not in the first version).** A firmware mode for calibrating in
  clean water, driven step by step from a guided procedure in the GUI. The messages and
  commands will be added here before either side implements it. `z`/`Z` (blank) are the first
  building block and may be folded into it.

- Detection rule, thresholds and the final `why` fields: decided from spirulina, chlorella
  and clean-water tests.
- Whether a direct gain command (e.g. `pg64`) and integration-time commands are worth adding.
- Whether `+`/`-` are still useful once the GUI has sliders.
- Whether the blank should survive a reset (needs flash storage, more relevant on the boat).
- Nano ESP32: expected change is only `board` in `hello`.
