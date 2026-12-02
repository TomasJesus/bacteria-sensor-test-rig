/*
 * ===========================================================================================
 *  BacteriaSensor.h  -  cyanobacteria sensor for the boat
 *  THIS IS THE ONLY FILE YOU NEED. Include it in main.cpp:   #include "BacteriaSensor.h"
 * ===========================================================================================
 *
 * What it does: shines a blue and an amber LED into the water sample, reads the AS7341
 * spectral sensor and tells you whether cyanobacteria are likely in the sample.
 * You do not need to know how; everything else in this library is internal.
 *
 * QUICK START (non-blocking, recommended):
 *
 *     void setup() {
 *         bacteria_begin();                        // once
 *     }
 *     void loop() {
 *         bacteria_update();                       // EVERY loop, keep loop() fast
 *         if (time_for_a_sample) bacteria_start_test();
 *
 *         bacteria_result_t r;
 *         if (bacteria_get_result(&r)) {           // true once, when the test is finished
 *             if (r.answer == BACTERIA_CYANO_FOUND) { ... }
 *         }
 *     }
 *
 * SIMPLEST (blocking: your loop stops for 2..17 s while it measures):
 *
 *     bacteria_result_t r = bacteria_run_test();
 *
 * BEFORE FIRST USE: calibrate ONCE with clean tap water in the sample chamber, lid closed:
 *     bacteria_run_calibration();   (blocking, ~17 minutes)  or  bacteria_start_calibration()
 * The calibration is saved in flash and survives power-off. Calibrate again only if the
 * sample chamber, the LEDs or the sensor position change.
 *
 * FOR GOOD RESULTS:
 *   - The sample must be STILL (boat stopped, no sloshing) and DARK (closed chamber).
 *   - Wait 1-2 minutes after filling the chamber before testing.
 *   - A test takes ~2 s if nothing is found, ~17 s if something is found (it then repeats
 *     itself at 4 LED power levels to confirm).
 *
 * See README.md and examples/boat_main.cpp.
 */
#ifndef BACTERIA_SENSOR_H
#define BACTERIA_SENSOR_H

#include <stdbool.h>
#include <stdint.h>

/* ===========================================================================================
 *  1. HARDWARE SETTINGS  -  edit these for your board
 * ===========================================================================================
 * Wiring: AS7341 on I2C (3.3 V). Each LED bank is switched by one PWM pin through its driver.
 * Defaults below: Arduino Nano ESP32 wired like the bench rig. Use the pin names of your
 * board (D5, A4, ...). (#ifndef only lets the bench firmware override a value from its build
 * settings; just change the number after #define.)
 */

#ifndef BACTERIA_PIN_LED_BLUE
#define BACTERIA_PIN_LED_BLUE    D5    /* PWM pin of the blue (470 nm) LED bank */
#endif

#ifndef BACTERIA_PIN_LED_AMBER
#define BACTERIA_PIN_LED_AMBER   D6    /* PWM pin of the amber (593 nm) LED bank */
#endif

#ifndef BACTERIA_LED_ON_LEVEL
#define BACTERIA_LED_ON_LEVEL    HIGH  /* Pin level that turns the LEDs ON:
                                            HIGH = pin high -> LEDs on  (bench LED driver)
                                            LOW  = pin low  -> LEDs on  (inverted driver)
                                          Affects both LED pins, including the PWM dimming. */
#endif

#ifndef BACTERIA_PWM_FREQ_HZ
#define BACTERIA_PWM_FREQ_HZ     1000  /* LED PWM frequency */
#endif

#ifndef BACTERIA_PIN_SDA
#define BACTERIA_PIN_SDA         A4    /* I2C data  to the AS7341 */
#endif

#ifndef BACTERIA_PIN_SCL
#define BACTERIA_PIN_SCL         A5    /* I2C clock to the AS7341 */
#endif

#ifndef BACTERIA_START_I2C
#define BACTERIA_START_I2C       1     /* 1: bacteria_begin() starts I2C (Wire.begin).
                                          0: your code already started Wire itself */
#endif

#ifndef BACTERIA_CAL_FILE
#define BACTERIA_CAL_FILE        "/cal.bin"  /* calibration file in flash (LittleFS) */
#endif

#ifndef BACTERIA_BOARD_NAME
#define BACTERIA_BOARD_NAME      "boat"      /* only used in diagnostics */
#endif

/* ===========================================================================================
 *  2. MEASUREMENT SETTINGS  -  normally leave these alone
 * ===========================================================================================
 * Sensor gain (1, 2, 4, 8, 16, 32, 64, 128, 256 or 512) and LED power (10..100 %) of the first
 * run of a test. They must be covered by the calibration (bacteria_is_calibrated() tells you).
 * If the sample chamber reflects a lot and results say "saturated", lower the gain.
 */
#ifndef BACTERIA_GAIN
#define BACTERIA_GAIN            64
#endif

#ifndef BACTERIA_LED_POWER_PCT
#define BACTERIA_LED_POWER_PCT   100
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ===========================================================================================
 *  3. THE RESULT OF A TEST
 * =========================================================================================== */

typedef enum {
    BACTERIA_NO_RESULT = 0,  /* (empty result) */
    BACTERIA_CYANO_FOUND,    /* cyanobacteria likely in the sample */
    BACTERIA_NO_CYANO,       /* no cyanobacteria signal */
    BACTERIA_UNCERTAIN       /* no answer: see .reason; usually just test again later */
} bacteria_answer_t;

typedef struct {
    bacteria_answer_t answer;   /* THE answer */
    const char *text;           /* human-readable, e.g. "Cyanobacteria likely" */
    const char *reason;         /* why UNCERTAIN, short code, "" otherwise:
                                     "moving"         water moved during the test: keep it still
                                     "not_calibrated" run the calibration first
                                     "no_cal_point"   gain / power not covered by the calibration
                                     "saturated"      too much light: lower BACTERIA_GAIN
                                     "low_reflection" almost no light came back from the sample
                                     "near_threshold" signal right at the limit
                                     "inconsistent"   repeated runs disagreed
                                     "few_valid"      too few runs gave an answer
                                     "sensor_error"   AS7341 not responding: check wiring
                                     "busy"           a test or calibration was already running
                                     "timeout"        the test took far too long (blocking call) */
    bool other_algae;           /* information only: other (green) algae seen */

    /* Details for logging (optional) */
    int cyano_signal_pct;       /* cyanobacteria signal: rise over clean water, percent */
    int cyano_threshold_pct;    /* cyanobacteria are reported from this value up (~100 %) */
    int algae_signal_pct;       /* other-algae signal: rise over clean water, percent */
    int light_back_pct;         /* amber light the sample sent back, percent of clean water */
    int runs;                   /* sensor runs in this test: 1, or 9 with the confirmation */
    int runs_cyano;             /* how many of those said "cyanobacteria" */
    uint32_t duration_ms;       /* how long the test took */
} bacteria_result_t;

/* ===========================================================================================
 *  4. FUNCTIONS
 * =========================================================================================== */

/* ---- Start-up and the loop ---- */

/* Call once in setup(). Sets up the LED pins, I2C, the sensor and loads the calibration.
   Returns false if the AS7341 sensor was not found (check wiring; tests then report
   "sensor_error" and the library tries again at every new test). */
bool bacteria_begin(void);

/* Call in EVERY loop(). Does the measuring in small steps; never waits. */
void bacteria_update(void);

/* ---- Testing a sample ---- */

/* Start a test of the water in the chamber. Returns false only if a test or calibration is
   already running. The answer arrives later through bacteria_get_result(). */
bool bacteria_start_test(void);

/* True (once) when a test has finished; copies the answer into *result. */
bool bacteria_get_result(bacteria_result_t *result);

/* Blocking: start a test, wait for it (2..17 s) and return the answer. */
bacteria_result_t bacteria_run_test(void);

/* ---- Calibration (clean water, once) ---- */

/* Start the calibration (~17 minutes) with CLEAN water in the chamber, lid closed.
   Returns false if busy or the sensor is missing. */
bool bacteria_start_calibration(void);

/* Calibration progress, 0..100 (100 when finished). */
int bacteria_calibration_progress(void);

/* True (once) when the calibration has finished; *passed = true if it was saved. */
bool bacteria_get_calibration_result(bool *passed);

/* Blocking: calibrate (~17 min) and return true if it passed and was saved. */
bool bacteria_run_calibration(void);

/* True if a calibration is stored AND it covers BACTERIA_GAIN / BACTERIA_LED_POWER_PCT. */
bool bacteria_is_calibrated(void);

/* ---- Status ---- */

/* True while a test or calibration is running. */
bool bacteria_is_busy(void);

/* Stop a running test or calibration at once (LEDs off). A stopped test gives no result;
   a stopped calibration keeps the previous one. Call it e.g. before the boat moves off. */
void bacteria_stop(void);

/* True if the AS7341 sensor is answering. */
bool bacteria_sensor_found(void);

#ifdef __cplusplus
}
#endif

#endif /* BACTERIA_SENSOR_H */
