# firmware/

## Commands (run in this folder)
- Build: `pio run`. If `pio` is not on PATH it is at `%USERPROFILE%\.platformio\penv\Scripts\pio.exe`.
- Unit tests: `pio test -e native`. Needs gcc on PATH. On this PC: WinLibs GCC in
  `%LOCALAPPDATA%\Programs\winlibs\mingw64\bin` (on the user PATH; a terminal opened before it
  was added won't see it). Teammates need their own gcc (e.g. WinLibs or MSYS2).
- Upload / monitor (`pio run -t upload`, `pio device monitor`): only when asked. They take the COM port.

## Layout (docs/PLAN.md section 5)
- `lib/BacteriaSensor/`: the boat library (self-contained: zip the folder). `library.json` /
  `library.properties` (pulls in Adafruit AS7341), `README.md` for the boat team,
  `examples/boat_main.cpp`.
  - `src/BacteriaSensor.h`: the one file the boat uses: settings (pins, LED polarity, I2C, PWM,
    gain / power, all `#ifndef` so the bench overrides them in platformio.ini), the easy
    functions (sections 1-4) and the advanced ones for the companion app's Sensor page
    (section 5: status, live readings, per-run details, LED test, manual reading, gain / test
    power, calibration grid). `src/BacteriaSensor.c`: a thin portable wrapper (no algorithm).
    `examples/`: `boat_main.cpp`, `sensor_page_main.cpp`.
  - `src/internal/`: PORTABLE module, plain C. `bs_sensor` (LEDs, readings, test sequence
    state machine, confirmation sweep over LED duty, calibration runs, flash record),
    `bs_detect` (pure analysis + decision on channel ratios), `bs_cal` (pure calibration maths
    + checks), `bs_types.h`, `bs_hw.h` (interface).
  - `src/internal/bs_hw_arduino.cpp`: implements `bs_hw.h` with Arduino + Adafruit AS7341 +
    LittleFS (calibration file `/cal.bin`, ~9.3 kB). ESP8266 and ESP32 (ledc PWM). Whole file
    inside `#if defined(ARDUINO)`, so it compiles to nothing in the native tests.
- `lib/bench_link/`: BENCH ONLY, plain C. `bl_parse` (command input), `bl_json` (line writer),
  `bl_app` (protocol commands, busy rules, cycle, stream, auto test, state-change messages).
- `src/main.cpp`: Arduino glue only (Serial ↔ `bl_app`). Includes `BacteriaSensor.h` so
  PlatformIO links the library; the bench itself calls the internals (`-I .../src/internal`).
- `test/`: Unity tests for the native env. `test_bench/fake_hw.c` is a fake `bs_hw.h` (its fake
  flash survives `boot()` but not `fake_hw_reset()`).
- `.pio/` holds build output and downloaded libraries (Adafruit AS7341 + BusIO). Never edit it.

## Rules
- `src/internal/` (except `bs_hw_arduino.cpp`) and `BacteriaSensor.c` must not include
  `Arduino.h`, any library header, or anything from `bench_link`. No printing, no `malloc`,
  no blocking waits (only the opt-in `bacteria_run_*` helpers wait, via `bs_hw_yield`). They
  talk to hardware only through `bs_hw.h`.
- The boat only sees `BacteriaSensor.h`: keep its functions simple, documented and stable. The
  detection algorithm lives in `src/internal/` and is not changed through the wrapper.
- Prefer integer maths in the portable code (the ESP8266 has no FPU), e.g. ratios as percent.
- C headers get `extern "C"` guards so the C++ files can include them.
- Pin values live only in the settings section of `BacteriaSensor.h` (bench: overridden in
  `platformio.ini`); board `#if`s only in `bs_hw_arduino.cpp`.
- Every sensor wait has a timeout (the Adafruit `checkReadingProgress()` has none).
- `bench_link` builds each JSON line in a buffer with `snprintf` and writes it in one call.
- Bump `fw_ver` in `hello` when behaviour visible over serial changes.
- Keep it readable for C programmers: plain C style, few C++ features, short comments on ESP-specific calls.
