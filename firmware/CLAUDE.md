# firmware/

## Commands (run in this folder)
- Build: `pio run`. If `pio` is not on PATH it is at `%USERPROFILE%\.platformio\penv\Scripts\pio.exe`.
- Unit tests: `pio test -e native`. Needs gcc on PATH. On this PC: WinLibs GCC in
  `%LOCALAPPDATA%\Programs\winlibs\mingw64\bin` (on the user PATH; a terminal opened before it
  was added won't see it). Teammates need their own gcc (e.g. WinLibs or MSYS2).
- Upload / monitor (`pio run -t upload`, `pio device monitor`): only when asked. They take the COM port.

## Layout (docs/PLAN.md section 5)
- `lib/bacteria_sensor/`: PORTABLE module, plain C. `bs_sensor` (LEDs, readings, test sequence
  state machine, confirmation sweep over LED duty, calibration runs, flash record), `bs_detect`
  (pure analysis + decision on channel ratios),
  `bs_cal` (pure calibration maths + checks), `bs_types.h`, `bs_hw.h` (interface).
- `lib/bs_hw_arduino/`: implements `bs_hw.h` with Arduino + Adafruit AS7341 + LittleFS (the
  calibration table is the file `/cal.bin`, ~9.3 kB). Pins in `board_pins.h`.
- `lib/bench_link/`: BENCH ONLY, plain C. `bl_parse` (command input), `bl_json` (line writer),
  `bl_app` (protocol commands, busy rules, cycle, stream, auto test, state-change messages).
- `src/main.cpp`: Arduino glue only (Serial ↔ `bl_app`).
- `test/`: Unity tests for the native env. `test_bench/fake_hw.c` is a fake `bs_hw.h` (its fake
  flash survives `boot()` but not `fake_hw_reset()`).
- `.pio/` holds build output and downloaded libraries (Adafruit AS7341 + BusIO). Never edit it.

## Rules
- `bacteria_sensor` must not include `Arduino.h`, any library header, or anything from `bench_link`.
  No printing, no `malloc`, no blocking waits. It talks to hardware only through `bs_hw.h`.
- Prefer integer maths in the portable code (the ESP8266 has no FPU), e.g. ratios as percent.
- C headers get `extern "C"` guards so the C++ files can include them.
- Pin numbers and board `#if`s live only in the hardware layer.
- Every sensor wait has a timeout (the Adafruit `checkReadingProgress()` has none).
- `bench_link` builds each JSON line in a buffer with `snprintf` and writes it in one call.
- Bump `fw_ver` in `hello` when behaviour visible over serial changes.
- Keep it readable for C programmers: plain C style, few C++ features, short comments on ESP-specific calls.
