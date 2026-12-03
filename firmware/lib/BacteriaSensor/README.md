# BacteriaSensor

Tells you whether a water sample contains cyanobacteria. Hardware: an AS7341 spectral sensor
(I2C) plus a blue and an amber LED bank, each switched by one PWM pin.

**You only work with one file: `src/BacteriaSensor.h`.** It has the pin settings at the top
and every function you can call, with a comment for each. Everything in `src/internal/` is the
measuring and detection code; you never need to open or change it.

## Install

**PlatformIO:** copy the whole `BacteriaSensor` folder into your project's `lib/` folder. The
Adafruit AS7341 driver it needs is installed automatically. Board: Arduino Nano ESP32
(`board = arduino_nano_esp32`, `framework = arduino`).

## Set up (once)

1. Open `src/BacteriaSensor.h`, section **1. HARDWARE SETTINGS**: set the two LED pins and the
   two I2C pins of your board. If your LED driver turns the LEDs on with a LOW pin, change
   `BACTERIA_LED_ON_LEVEL` from `HIGH` to `LOW`. Set `BACTERIA_START_I2C` to 0 if your own code
   already calls `Wire.begin()`.
2. In `main.cpp`: `#include "BacteriaSensor.h"`, call `bacteria_begin()` in `setup()` and
   `bacteria_update()` in every `loop()`.
3. **Calibrate once**: clean tap water in the sample chamber, chamber closed, then call
   `bacteria_run_calibration()` (takes about 30 minutes). It is saved in flash and kept after
   power-off. Calibrate again only if the chamber, LEDs or sensor are moved or changed.

## Use

```cpp
#include "BacteriaSensor.h"

void setup() {
    bacteria_begin();
}

void loop() {
    bacteria_update();                         // every loop

    if (time_for_a_sample) bacteria_start_test();

    bacteria_result_t r;
    if (bacteria_get_result(&r)) {             // true once, when the test is done
        if (r.answer == BACTERIA_CYANO_FOUND)      { /* cyanobacteria likely */ }
        else if (r.answer == BACTERIA_NO_CYANO)    { /* none found */ }
        else /* BACTERIA_UNCERTAIN */              { /* no answer: r.reason says why */ }
    }
}
```

Or blocking, in one line (your loop stops for 2–17 s): `bacteria_result_t r = bacteria_run_test();`

A full example is in `examples/boat_main.cpp`.

## Companion app: Sensor page and telemetry (optional)

Section **5. ADVANCED** of `BacteriaSensor.h` gives you the data and controls the companion
app's Sensor page needs. You only pass the values on (Bluetooth, SD card); you don't need to
understand them.

| The app wants | You call |
|---|---|
| Sensor status for telemetry (busy, calibrated, LED, gain, calibration progress) | `bacteria_get_status(&s)` |
| Live channel readings (single reads and every phase of a test / calibration) | `bacteria_get_reading(&r)` every loop |
| Details of each run of a test | `bacteria_get_run(&run)` every loop |
| LED test button | `bacteria_set_led(BACTERIA_LED_BLUE / _AMBER / _OFF, power)` |
| Manual reading button | `bacteria_read_now()` (or blocking `bacteria_run_reading(&r)`) |
| Test run / calibration buttons | `bacteria_start_test()` / `bacteria_start_calibration()` |
| Change gain / test power for diagnosis | `bacteria_set_gain(i)` / `bacteria_set_test_power(pct)` |
| Calibration grid and point details | `bacteria_get_calibration_summary(&sum)` / `bacteria_get_calibration_point(...)` |

Everything is refused (returns `false`) while a test or calibration runs, so a button pressed at
the wrong time does no harm. An LED test never changes how tests measure. A runnable example
with all of it (Serial standing in for Bluetooth) is in `examples/sensor_page_main.cpp`.

## Good to know

- **The sample must be still and dark** during a test: boat stopped, chamber closed. Moving
  water gives `UNCERTAIN` with reason `"moving"` (never a false "found").
- A test takes **~2 s** when nothing is found and **~17 s** when something is found (it then
  repeats itself at 4 LED power levels to confirm).
- `UNCERTAIN` is normal now and then. Test again later. The `reason` codes are listed in
  `BacteriaSensor.h` next to the result struct.
- Log `r.text`, `r.cyano_signal_pct`, `r.runs` and `r.runs_cyano` with the GPS position for telemetry
- Call `bacteria_stop()` if the boat has to move off during a test.
- It only says if it's present or not, not how much
