// Bacteria sensor bench test firmware.
//
// This file is only Arduino glue. The work happens in:
//   lib/bacteria_sensor/  portable module: LEDs, readings, test sequence, detection (goes on the boat)
//   lib/bs_hw_arduino/    hardware layer: pins, PWM, AS7341 driver
//   lib/bench_link/       bench protocol: commands and JSON messages (docs/PROTOCOL.md)
//
// Serial 115200 baud. Type ? in a serial monitor for the command list.

#include <Arduino.h>

#include "bl_app.h"
#include "bs_hw_arduino.h"
#include "bs_sensor.h"

// Each line is written in one call, so a JSON line is never split by other output.
static void write_line(const char *data, size_t len)
{
    Serial.write(reinterpret_cast<const uint8_t *>(data), len);
}

void setup()
{
    bs_hw_arduino_begin();  // LED pins low first, then PWM, Wi-Fi off, I2C

    Serial.begin(115200);

    bs_config_t cfg;
    bs_default_config(&cfg);
    bl_app_init(write_line, &cfg);  // starts the sensor, prints hello + state
}

void loop()
{
    while (Serial.available() > 0) {
        bl_app_feed(static_cast<char>(Serial.read()));
    }
    bl_app_update(millis());
}
