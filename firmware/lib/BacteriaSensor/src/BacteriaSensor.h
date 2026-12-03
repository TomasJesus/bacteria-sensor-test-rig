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
 *     bacteria_run_calibration();   (blocking, ~30 minutes)  or  bacteria_start_calibration()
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

/* Start the calibration (~30 minutes) with CLEAN water in the chamber, lid closed.
   Returns false if busy or the sensor is missing. */
bool bacteria_start_calibration(void);

/* Calibration progress, 0..100 (100 when finished). */
int bacteria_calibration_progress(void);

/* True (once) when the calibration has finished; *passed = true if it was saved. */
bool bacteria_get_calibration_result(bool *passed);

/* Blocking: calibrate (~30 min) and return true if it passed and was saved. */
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

/* ===========================================================================================
 *  5. ADVANCED: live data, diagnosis and calibration details
 * ===========================================================================================
 * Everything above is enough to find cyanobacteria. This section is for the companion app's
 * Sensor page (calibrating and diagnosing the sensor) and for detailed logging to the SD card.
 * You only pass these values on (telemetry, log); you do not need to understand them.
 * All of it is non-blocking except bacteria_run_reading().
 */

/* ---- Names used below ---- */

#define BACTERIA_NUM_CHANNELS 10   /* F1..F8, Clear, NIR (see bacteria_channel_name) */
#define BACTERIA_NUM_GAINS    11   /* gain index 0..10 = 0.5x, 1x, 2x, ... 512x */
#define BACTERIA_NUM_POWERS   10   /* calibrated LED power steps: 10, 20, ... 100 % */

typedef enum {
    BACTERIA_LED_OFF = 0,
    BACTERIA_LED_BLUE,             /* 470 nm bank */
    BACTERIA_LED_AMBER             /* 593 nm bank */
} bacteria_led_t;

/* Channel name ("F1".."F8", "Clear", "NIR") and centre wavelength in nm (0 for Clear). */
const char *bacteria_channel_name(int channel);
int         bacteria_channel_nm(int channel);

/* Gain name for a gain index 0..10: "0.5x", "1x", ... "512x". */
const char *bacteria_gain_name(int gain_index);

/* ---- Status snapshot (for telemetry) ---- */

typedef struct {
    bool sensor_found;
    bool busy;                     /* a test or calibration is running */
    bool testing;
    bool calibrating;
    int  calibration_progress;     /* 0..100 */
    bool calibration_stored;       /* a calibration is saved in flash */
    bool calibration_covers;       /* ... and covers the current gain and test power */
    bacteria_led_t led;            /* LED on right now */
    int  led_power_pct;            /* its power */
    int  gain_index;               /* sensor gain now (0..10) */
    int  test_power_pct;           /* LED power of the first run of a test */
    int  full_scale;               /* largest possible reading (counts) */
} bacteria_status_t;

void bacteria_get_status(bacteria_status_t *status);

/* ---- Live channel readings ---- */

typedef struct {
    uint16_t ch[BACTERIA_NUM_CHANNELS];         /* raw counts, 0..full_scale */
    bool     saturated[BACTERIA_NUM_CHANNELS];  /* too bright to trust */
    bacteria_led_t led;                         /* LED that was on during the reading */
    int      led_power_pct;
    int      gain_index;
    int      full_scale;
    const char *source;  /* "single" (bacteria_read_now), "test" or "calibration" */
    const char *phase;   /* during a test / calibration: "dark1", "blue", "dark2", "amber";
                            "" for a single reading */
    uint32_t ms;         /* board time of the reading (millis) */
} bacteria_reading_t;

/* True (once) when a new reading arrived: single readings, and every phase of a test or
   calibration (~8 per second while one runs). Only the newest is kept. */
bool bacteria_get_reading(bacteria_reading_t *reading);

/* Take one reading with the LEDs as they are now (use with bacteria_set_led). The result
   arrives through bacteria_get_reading() (~0.1 s). False while a test / calibration runs. */
bool bacteria_read_now(void);

/* Blocking version: one reading, returned in *reading (~0.1 s). False if refused. */
bool bacteria_run_reading(bacteria_reading_t *reading);

/* ---- LED test ---- */

/* Turn one LED bank on at power_pct (0..100) or both off (BACTERIA_LED_OFF). Refused (false)
   while a test or calibration runs. Tests and calibrations turn the LEDs off first and always
   use their own power, so an LED test never changes how tests measure. */
bool bacteria_set_led(bacteria_led_t led, int power_pct);

/* ---- Settings for diagnosis (kept until restart; the defaults are in section 2) ---- */

/* Sensor gain index 0..10 (see bacteria_gain_name). Refused while busy. Tests at a gain the
   calibration does not cover answer "no_cal_point". */
bool bacteria_set_gain(int gain_index);

/* LED power of the first run of a test, 10..100 %. Refused while busy. */
bool bacteria_set_test_power(int power_pct);

/* ---- Details of each run of a test (for the per-run view and the SD log) ---- */
/* A test is 1 run, or 9 runs when it confirms a finding. Each run has its own answer; the
   test's answer (bacteria_get_result) comes from all of them. */

typedef struct {
    int  run;                    /* 1 = first run, 2.. = confirmation runs */
    int  runs_planned;           /* 1, or 9 once a confirmation started */
    int  pass;                   /* 0 = first run, 1 / 2 = confirmation pass */
    int  gain_index;
    int  led_power_blue_pct;
    int  led_power_amber_pct;
    bool saturated;
    uint16_t dark1[BACTERIA_NUM_CHANNELS];      /* averaged raw counts of each phase */
    uint16_t blue[BACTERIA_NUM_CHANNELS];
    uint16_t dark2[BACTERIA_NUM_CHANNELS];
    uint16_t amber[BACTERIA_NUM_CHANNELS];
    bacteria_answer_t answer;    /* what this run alone said */
    const char *reason;          /* why this run was uncertain, "" otherwise (codes as above) */
    bool calibrated;             /* the signals below are valid */
    int  cyano_signal_pct;       /* cyanobacteria signal (rise over clean water) */
    int  cyano_threshold_pct;
    int  algae_signal_pct;       /* other-algae signal */
    int  algae_threshold_pct;
    int  pc_signal_pct;          /* phycocyanin band, reported only */
    int  light_back_blue_pct;    /* light the sample sent back, percent of clean water */
    int  light_back_amber_pct;
    int  moving_blue_pct;        /* how much the light changed during the run (moving water) */
    int  moving_amber_pct;
    uint32_t ms;                 /* board time when the run finished */
} bacteria_run_t;

/* True (once) when a run of a test finished. Call it every loop during a test to see each
   run; only the newest is kept. */
bool bacteria_get_run(bacteria_run_t *run);

/* ---- Calibration details (for the calibration grid on the Sensor page) ---- */

typedef struct {
    bool stored;                 /* a calibration is saved (false: the rest is empty) */
    int  usable_blue;            /* usable points, out of 110 per LED */
    int  usable_amber;
    /* One text per gain index (row) with one letter per power step 10..100 % (column):
       'o' usable, 's' saturated, 'a' light leak, 'w' too weak, 'u' unstable, '-' not measured.
       During a calibration the rows fill in as it goes. */
    char blue[BACTERIA_NUM_GAINS][BACTERIA_NUM_POWERS + 1];
    char amber[BACTERIA_NUM_GAINS][BACTERIA_NUM_POWERS + 1];
} bacteria_cal_summary_t;

void bacteria_get_calibration_summary(bacteria_cal_summary_t *summary);

typedef struct {
    const char *status;          /* "ok", "saturated", "ambient_light", "weak", "unstable", "none" */
    int  threshold_pct;          /* detection threshold at this point, 0 unless "ok" */
    int16_t  blank[BACTERIA_NUM_CHANNELS];   /* clean-water level per channel */
    uint16_t noise[BACTERIA_NUM_CHANNELS];   /* run-to-run noise per channel */
} bacteria_cal_point_t;

/* One point of the calibration: LED (BLUE or AMBER), gain index 0..10, power 10, 20 .. 100 %.
   False for an invalid point. */
bool bacteria_get_calibration_point(bacteria_led_t led, int gain_index, int power_pct,
                                    bacteria_cal_point_t *point);

/* Forget the stored calibration (also erases it from flash). Refused while busy. */
bool bacteria_clear_calibration(void);

#ifdef __cplusplus
}
#endif

#endif /* BACTERIA_SENSOR_H */
