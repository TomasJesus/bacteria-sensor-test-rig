# Bacteria sensor test rig (Semester Project 3)

Two independent programs, connected only by docs/PROTOCOL.md:

- firmware/ – PlatformIO, Arduino framework, Wemos D1 mini clone (ESP8266, CH340, board d1_mini).
  Will later move to an Arduino Nano ESP32.
  Drives a blue (470 nm) and an amber (593 nm) LED bank and reads an AS7341 spectral sensor.
  Does ALL the analysis and decides whether bacteria are detected.
  Pins: blue bank D5, amber bank D6 (both PWM, high-side BD139+BC638 drivers, HIGH = on),
  AS7341 on I2C SDA=D2, SCL=D1, 3V3. Serial 115200 baud.
- gui/ – Python 3 + PySide6 + pyserial desktop test console. Shows one bar per AS7341 channel,
  LED and sensor control buttons, a detection banner and a raw log.
  Display and control ONLY. It never computes, filters or judges sensor data.
  This is a bench test tool and is not part of the final boat.

Firmware has three parts:
- lib/BacteriaSensor/: the library that goes on the boat (zip this folder for the boat team).
  - src/BacteriaSensor.h(+.c): the ONLY interface the boat uses: pin settings + easy functions
    (bacteria_begin / update / start_test / get_result / run_calibration ...).
  - src/internal/: PORTABLE plain C (bs_sensor, bs_detect, bs_cal, bs_types, bs_hw.h):
    measurement sequence, analysis, detection. Must not depend on the bench parts or on Arduino.
  - src/internal/bs_hw_arduino.cpp: hardware layer, the only place with Arduino, pin and
    sensor-library calls (pins come from BacteriaSensor.h).
- lib/bench_link/ + src/main.cpp: bench parts (serial protocol, commands, LED cycle, streaming):
  test harness only, stays here. They use the internals directly.

The full plan is in docs/PLAN.md. Read it before starting larger tasks.
Background on the wider boat project is in docs/PROJECT.md. Do not edit it unless asked.
Each side has its own CLAUDE.md (firmware/, gui/) with build and run details.

## Rules
- docs/PROTOCOL.md is the contract. Change it first, then update both sides. Bump "proto" on breaking changes.
- Firmware: no delay() in loop(), use millis() state machines. Keep logic in portable C and
  Arduino/hardware calls in a thin hardware layer. Print only complete lines, never part of a JSON line.
- GUI: every feature must also work with `python -m sensor_console --fake` (simulated device).
- You cannot see the hardware. Compile firmware with `pio run`; I flash and test, then report back.
- Never upload firmware or open a serial port without asking: only one program can own the COM port.
- Be honest about limits: this is a proof of concept, not a calibrated instrument.
- Ask before changing anything outside this folder.