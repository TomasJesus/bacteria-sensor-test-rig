/*
 * bs_sensor.h - portable bacteria sensor module: LEDs, readings, test sequence, detection.
 *
 * PORTABLE: plain C, talks to hardware only through bs_hw.h. Never prints, never blocks.
 *
 * Usage (bench firmware or boat firmware):
 *   bs_config_t cfg;  bs_default_config(&cfg);  bs_init(&cfg);
 *   once, in clean water:  bs_start_sequence(BS_SEQ_CAL);  wait for bs_take_calibration()
 *                          (walks every gain x duty 10..100 %, about 17 minutes)
 *   loop:  bs_update(now_ms);
 *          bs_start_sequence(BS_SEQ_SAMPLE) when a measurement is wanted;
 *          if (bs_take_result(&m, &d) && d.state != BS_DET_CONFIRM) { ... use / log d.state ... }
 *
 * Results are handed out once: each bs_take_* returns true once per new item.
 * The calibration is kept in the board's non-volatile store (bs_hw_store_*) and loaded by
 * bs_init(). It covers every gain and duty step, so settings can change freely afterwards.
 */
#ifndef BS_SENSOR_H
#define BS_SENSOR_H

#include "bs_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Defaults: ATIME 29, ASTEP 599 (~50 ms per half reading), gain 64x, duty 50/50 %,
   settle 20 ms, 4 samples per phase, placeholder detection and calibration settings. */
void bs_default_config(bs_config_t *cfg);

/* LEDs off, load the stored calibration, start the sensor. Returns false if the AS7341 did
   not answer (module still works for LEDs; bs_retry_sensor() can try again). */
bool bs_init(const bs_config_t *cfg);

/* Call as often as possible (every loop()). */
void bs_update(uint32_t now_ms);

/* ---- LEDs (refused with BS_ERR_BUSY while a sequence runs) ---- */
bs_result_t bs_set_led(bs_led_t led);
bs_result_t bs_set_duty(bs_led_t bank, int pct);  /* bank BLUE or AMBER, pct 0..100 */
bs_led_t    bs_get_led(void);
uint8_t     bs_get_duty(bs_led_t bank);

/* ---- Sensor settings ---- */
bs_result_t bs_set_gain_index(int idx);           /* clamped to 0..10 */
uint8_t     bs_get_gain_index(void);
const char *bs_gain_name(uint8_t idx);            /* "0.5x" .. "512x" */
uint8_t     bs_get_atime(void);
uint16_t    bs_get_astep(void);
uint16_t    bs_get_fs(void);                      /* min((atime+1)*(astep+1), 65535) */
bool        bs_sensor_ok(void);
bs_result_t bs_retry_sensor(void);                /* re-run sensor init (not while busy) */

/* ---- Single readings with the current LEDs ---- */
bs_result_t bs_request_reading(void);   /* ok if one is already pending */
bool        bs_reading_pending(void);   /* a single reading is in progress */

/* ---- Test sequence: dark1 -> blue -> dark2 -> amber, LEDs off afterwards ----
   SAMPLE: one test at the current settings. If it says "cyano" or "uncertain" (and a
           calibration exists), a confirmation sweep follows by itself: cfg.detect.confirm_passes passes over the
           duties cfg.detect.confirm_duty (both LEDs) that are calibrated at the current gain
           (2 x 4 = 8 more sequences by default). The gain and the user's duties stay as set.
   CAL:    the calibration grid: for every gain and duty step (both LEDs at that duty),
           cfg.cal.runs sequences with clean water. The gain steps through all values and is
           set back afterwards. If the grid has usable points it replaces the stored one. */
bs_result_t bs_start_sequence(bs_seq_kind_t kind);
bool        bs_sequence_running(void);  /* a SAMPLE or CAL job is running */
bool        bs_calibrating(void);       /* a CAL job is running */
void        bs_abort(void);             /* stop sequence / pending reading, LEDs off */

/* ---- Calibration (clean water) ---- */
bool            bs_has_calibration(void);      /* a passed calibration is stored */
bool            bs_calibration_matches(void);  /* ... and has usable points for the current gain and duties */
const bs_cal_t *bs_get_calibration(void);
bs_result_t     bs_clear_calibration(void);    /* also erases it from the store */

/* ---- Outputs, each handed out once ---- */
/* A finished reading: a single reading, or one phase of a sequence (from_sequence = true). */
bool bs_take_reading(bs_reading_t *out);
/* A finished sequence (one per run / calibration run). For BS_SEQ_CAL, d->state is
   BS_DET_NO_DATA. For SAMPLE, BS_DET_CONFIRM means more sequences of this test follow;
   d->run_state is what this sequence alone said, d->votes the tally so far. */
bool bs_take_result(bs_measurement_t *m, bs_detection_t *d);
/* A calibration grid step finished: its blue and amber points are in bs_get_calibration(). */
bool bs_take_cal_step(uint8_t *gain_index, uint8_t *duty_step);
/* A finished calibration (passed or failed). */
bool bs_take_calibration(bs_cal_result_t *out);
/* An error that happened inside bs_update() (e.g. BS_ERR_SENSOR_TIMEOUT), else BS_OK. */
bs_result_t bs_take_error(void);

const bs_config_t *bs_get_config(void);

#ifdef __cplusplus
}
#endif

#endif /* BS_SENSOR_H */
