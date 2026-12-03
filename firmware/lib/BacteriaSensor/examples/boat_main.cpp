// Example main.cpp for the boat: everything the boat needs from the bacteria sensor.
// Copy what you need into your own main.cpp. The only include is BacteriaSensor.h.
//
// Set your pins first: section 1 of src/BacteriaSensor.h.

#include <Arduino.h>
#include "BacteriaSensor.h"

static uint32_t last_test_ms = 0;

void setup()
{
    Serial.begin(115200);

    if (!bacteria_begin()) {
        Serial.println("Bacteria sensor: AS7341 not found, check the wiring");
    }
    if (!bacteria_is_calibrated()) {
        Serial.println("Bacteria sensor: not calibrated. Put CLEAN water in the chamber, close it,");
        Serial.println("then call bacteria_run_calibration() once (~30 min).");
    }
}

void loop()
{
    bacteria_update();  // every loop

    // Example: test every 5 minutes. On the boat: when stopped, chamber filled, 1-2 min settled.
    if (!bacteria_is_busy() && millis() - last_test_ms > 5UL * 60UL * 1000UL) {
        last_test_ms = millis();
        bacteria_start_test();
    }

    bacteria_result_t r;
    if (bacteria_get_result(&r)) {
        switch (r.answer) {
        case BACTERIA_CYANO_FOUND:
            Serial.println("CYANOBACTERIA FOUND");
            break;
        case BACTERIA_NO_CYANO:
            Serial.println("no cyanobacteria");
            break;
        default:
            Serial.print("no answer, reason: ");
            Serial.println(r.reason);  // e.g. "moving": keep the sample still
            break;
        }
        // Worth logging with the GPS position:
        Serial.printf("  %s | signal %d %% (limit %d %%) | runs %d (%d cyano) | %lu ms\n",
                      r.text, r.cyano_signal_pct, r.cyano_threshold_pct, r.runs, r.runs_cyano,
                      (unsigned long)r.duration_ms);
    }

    // Before the boat moves off:  if (bacteria_is_busy()) bacteria_stop();

    // ... the rest of the boat: motors, GPS, radio ... (keep loop() fast, no long delay())
}

// The same test, blocking (simplest, but loop() stops for 2..17 s):
//     bacteria_result_t r = bacteria_run_test();
//     if (r.answer == BACTERIA_CYANO_FOUND) { ... }
