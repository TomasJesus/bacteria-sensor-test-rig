# Project background

> Background for anyone (or any AI assistant) working in this repo. It explains where the
> bacteria sensor fits in the wider project. It is a snapshot from late November 2026 and
> may go out of date; check with Tomás if something here conflicts with the code or the other docs.

## The course project

- **Semester Project 3D**, Mechatronics Engineering (BEng), University of Southern Denmark (SDU Sønderborg).
- Applied / product development track: the project has to tell a clear story of
  **user need → concept → build → validation**.
- Team of six. Total budget **2000 DKK**. Parts are bought only from Farnell or RS Denmark.
- Deadline: **before Christmas 2026**. A custom PCB is required as part of the project.

## The vehicle: Algae Bloom Sentinel

An autonomous surface boat that detects **cyanobacteria (blue-green algae) blooms** in water
and logs where they are.

Main subsystems (most are **not** part of this repo):

| Subsystem | Hardware |
|---|---|
| Controller | Arduino Nano ESP32 (ordered, not yet arrived) |
| Propulsion | 2 × MIKROE-6596 24 V brushed DC motors, L298N driver |
| Power | EREMIT 12.8 V 6 Ah LFP pack, boost converter to 24 V |
| Position | Adafruit Ultimate GPS Breakout v3 (MTK3339) |
| Bacteria sensing | AS7341 spectral sensor + blue and amber excitation LEDs (**this repo**) |
| Turbidity | Turbidity sensor, planned, not yet integrated |
| Filtering | Only if time allows |

## How the bacteria sensor works

Fluorescence sensing inside a **light-sealed box**. Water flows in and out through a light trap
(similar to a film-developing tank), so outside light stays out.

- **Blue LED, 470 nm**: excites chlorophyll-a, present in all algae and cyanobacteria.
  Chlorophyll fluoresces around 680 nm (AS7341 channel F8).
- **Amber LED, 593 nm**: excites phycocyanin, a pigment specific to cyanobacteria. It fluoresces
  around 650 nm, which shows up in channels F7/F8.
- The two LEDs are **never on at the same time**. A measurement cycles
  dark → blue → dark → amber, and the dark readings are subtracted to remove background.
- Comparing the amber-excited signal with the blue-excited signal is what separates
  cyanobacteria from other algae.
- Excitation light that reaches the sensor directly shows up strongly in the channels near the
  LED wavelengths (F3 at 480 nm for blue, F6 at 590 nm for amber). The fluorescence signal in
  F7/F8 is much smaller, so the display needs to make small values visible.

**This is a proof of concept, not a calibrated instrument.** Tests use dried (dead) spirulina
powder (a cyanobacterium), with chlorella (a green alga) as a control and clean water as a blank.
Real blooms cannot be tested because the semester ends in winter, so all validation is indoors.

## Current hardware for this repo

Development happens on a **Wemos D1 mini clone (ESP8266, ESP-12F, CH340 USB)**, PlatformIO
board `d1_mini`, while the Nano ESP32 is on its way.

- **LED banks:** 5 blue + 5 amber LEDs inside the box, plus one blue and one yellow indicator LED
  outside that light together with their bank. The module is common cathode (each LED has its
  own resistor on the + side, one shared ground).
- **Drivers:** each bank is switched high-side by a BD139 (NPN) driving a BC638 (PNP).
  Pin HIGH = bank on. PWM brightness per bank.
- **Pins:** blue bank D5, amber bank D6, AS7341 on I2C SDA = D2, SCL = D1, powered from 3V3.
- **Power:** from the laptop over USB during bench tests.
- **Status:** LED on/off and PWM work. AS7341 readings, gain control and the
  dark/blue/amber test sequence work. Not yet tested with spirulina samples.

## Moving to the Nano ESP32 later

- Different pins and native USB serial. PWM and timing will need checking again.
- The firmware should keep hardware-specific code in a thin layer so this move only touches that layer.
- The GUI and the serial protocol should not need to change.
- The final electronics will be on the team's custom PCB, so pin assignments may change again.

## Where this repo fits

- `firmware/`: the sensor code. It will eventually become part of the boat's firmware.
- `gui/`: a **bench test tool on the PC only**. It does not go on the boat. It is used to test the
  sensor, check the LEDs and show what the firmware decides during demos and validation.

## Team and code conventions

- The team's firmware background is C in PlatformIO / VS Code. Coding class used bare-metal AVR C
  on a classic Arduino Nano. The ESP code uses the Arduino framework because register-level code
  does not carry over to ESP chips.
- Firmware should stay readable for teammates who know C well: plain C-style logic, few C++ tricks,
  short comments explaining anything ESP-specific.
- When stating results or limits (sensor accuracy, what a test shows), be honest about the
  limitations. The project values clear scope over overclaiming.
