// Example: the data and buttons behind the companion app's Sensor page.
// Serial stands in for the Bluetooth link here: replace print_* with "send to the app".
// Only BacteriaSensor.h is needed. See boat_main.cpp for the normal test flow.
//
// Type in the serial monitor (115200 baud):
//   b / a / o   blue LED on / amber LED on / LEDs off (LED test, 50 % power)
//   r           one reading with the LEDs as they are
//   t           a test run          c   calibration (clean water!)    s   stop
//   g / G       gain down / up      k   print the calibration grid

#include <Arduino.h>
#include "BacteriaSensor.h"

static uint32_t last_status_ms = 0;

static void print_reading(const bacteria_reading_t *r)
{
    Serial.printf("READING %s %s led=%d power=%d gain=%s ch=", r->source, r->phase, (int)r->led,
                  r->led_power_pct, bacteria_gain_name(r->gain_index));
    for (int i = 0; i < BACTERIA_NUM_CHANNELS; i++) {
        Serial.printf("%u%s%s", r->ch[i], r->saturated[i] ? "!" : "",
                      i < BACTERIA_NUM_CHANNELS - 1 ? "," : "\n");
    }
}

static void print_run(const bacteria_run_t *r)
{
    Serial.printf("RUN %d/%d pass %d gain=%s power=%d answer=%d reason=%s cyano=%d/%d "
                  "algae=%d/%d light=%d moving=%d\n",
                  r->run, r->runs_planned, r->pass, bacteria_gain_name(r->gain_index),
                  r->led_power_blue_pct, (int)r->answer, r->reason, r->cyano_signal_pct,
                  r->cyano_threshold_pct, r->algae_signal_pct, r->algae_threshold_pct,
                  r->light_back_amber_pct, r->moving_amber_pct);
}

static void print_status(void)
{
    bacteria_status_t s;
    bacteria_get_status(&s);
    Serial.printf("STATUS sensor=%d busy=%d testing=%d calibrating=%d progress=%d "
                  "cal_stored=%d cal_covers=%d led=%d led_power=%d gain=%s test_power=%d\n",
                  s.sensor_found, s.busy, s.testing, s.calibrating, s.calibration_progress,
                  s.calibration_stored, s.calibration_covers, (int)s.led, s.led_power_pct,
                  bacteria_gain_name(s.gain_index), s.test_power_pct);
}

static void print_calibration_grid(void)
{
    bacteria_cal_summary_t sum;
    bacteria_get_calibration_summary(&sum);
    Serial.printf("CAL stored=%d usable blue=%d amber=%d\n", sum.stored, sum.usable_blue,
                  sum.usable_amber);
    for (int g = 0; g < BACTERIA_NUM_GAINS; g++) {
        Serial.printf("  %5s blue %s amber %s\n", bacteria_gain_name(g), sum.blue[g], sum.amber[g]);
    }
}

void setup()
{
    Serial.begin(115200);
    bacteria_begin();
}

void loop()
{
    bacteria_update();

    // Live data: pass on whatever is new.
    bacteria_reading_t reading;
    if (bacteria_get_reading(&reading)) print_reading(&reading);

    bacteria_run_t run;
    if (bacteria_get_run(&run)) print_run(&run);

    bacteria_result_t result;
    if (bacteria_get_result(&result)) Serial.printf("RESULT %s\n", result.text);

    bool passed;
    if (bacteria_get_calibration_result(&passed)) Serial.printf("CALIBRATION %s\n", passed ? "passed" : "failed");

    // Status about once a second (part of the telemetry).
    if (millis() - last_status_ms >= 1000) {
        last_status_ms = millis();
        print_status();
    }

    // The Sensor page's buttons.
    if (Serial.available() > 0) {
        bacteria_status_t s;
        bacteria_get_status(&s);
        bool ok = true;
        switch (Serial.read()) {
        case 'b': ok = bacteria_set_led(BACTERIA_LED_BLUE, 50); break;
        case 'a': ok = bacteria_set_led(BACTERIA_LED_AMBER, 50); break;
        case 'o': ok = bacteria_set_led(BACTERIA_LED_OFF, 0); break;
        case 'r': ok = bacteria_read_now(); break;
        case 't': ok = bacteria_start_test(); break;
        case 'c': ok = bacteria_start_calibration(); break;
        case 's': bacteria_stop(); break;
        case 'g': ok = bacteria_set_gain(s.gain_index - 1); break;
        case 'G': ok = bacteria_set_gain(s.gain_index + 1); break;
        case 'k': print_calibration_grid(); break;
        default: break;
        }
        if (!ok) Serial.println("REFUSED (busy, or out of range)");
    }
}
