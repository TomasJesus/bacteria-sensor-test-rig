# firmware/

## Commands (run in this folder)
- Build: `pio run`. If `pio` is not on PATH it is at `%USERPROFILE%\.platformio\penv\Scripts\pio.exe`.
- Unit tests (once the `native` env exists): `pio test -e native`.
- Upload / monitor (`pio run -t upload`, `pio device monitor`): only when asked. They take the COM port.

## Layout
- Current `src/main.cpp` is the old hardware test sketch (text output, blocking test sequence).
  It is being replaced by the layout below, not extended. See docs/PLAN.md section 5.
- Target:
  - `lib/bacteria_sensor/`: portable module, plain C (`bs_*.c/.h`). `bs_hw.h` is the hardware interface.
  - `lib/bs_hw_arduino/`: implements `bs_hw.h` for each board. Pins in `board_pins.h`.
  - `lib/bench_link/`: command line parser + JSON line writer. Bench only.
  - `src/main.cpp`: bench app glue (setup/loop, LED cycle, stream timer).
  - `test/`: Unity tests for the native env.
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
