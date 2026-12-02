// Bacteria sensor bench test firmware.
//
// This file is only Arduino glue. The work happens in:
//   lib/BacteriaSensor/   the sensor library that goes on the boat. The boat uses only its
//                         BacteriaSensor.h; the bench uses its internals (src/internal/):
//                         bs_sensor (sequence, calibration), bs_detect, bs_cal, bs_hw_arduino
//   lib/bench_link/       bench protocol: commands and JSON messages (docs/PROTOCOL.md)
// The D1 mini pins are set in platformio.ini (build_flags).
//
// Serial 115200 baud. Type ? in a serial monitor for the command list.

#include <Arduino.h>

#if defined(ESP8266)
#include <ESP8266WiFi.h>
#endif

#include "BacteriaSensor.h"  // pulls in the library (and its pin settings)
#include "bl_app.h"
#include "bs_hw.h"
#include "bs_sensor.h"

// Each line is written in one call, so a JSON line is never split by other output.
static void write_line(const char *data, size_t len)
{
    Serial.write(reinterpret_cast<const uint8_t *>(data), len);
}

void setup()
{
    bs_hw_begin();  // LED pins low first, then PWM, I2C, flash store
#if defined(ESP8266)
    WiFi.mode(WIFI_OFF);  // radio not needed on the bench
#endif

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
