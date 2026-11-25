/*
 * bs_sensor.h - portable bacteria sensor module: LEDs, readings, test sequence, detection.
 *
 * PORTABLE: plain C, talks to hardware only through bs_hw.h. Never prints, never blocks.
 *
 * Usage (bench firmware or boat firmware):
 *   bs_config_t cfg;  bs_default_config(&cfg);  bs_init(&cfg);
 *   loop:  bs_update(now_ms);
 *          bs_start_sequence(BS_SEQ_SAMPLE) when a measurement is wanted;
 *          if (bs_take_result(&m, &d)) { ... use / log d.state ... }
 *
 * Results are handed out once: each bs_take_* returns true once per new item.
 */
#ifndef BS_SENSOR_H
#define BS_SENSOR_H

#include "bs_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Defaults: ATIME 29, ASTEP 599 (~50 ms per half reading), gain 64x, duty 50/50 %,
   settle 20 ms, 4 samples per phase, placeholder detection thresholds. */
void bs_default_config(bs_config_t *cfg);

/* LEDs off, start the sensor. Returns false if the AS7341 did not answer (module still
   works for LEDs; bs_retry_sensor() can try again). */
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

/* ---- Test sequence: dark1 -> blue -> dark2 -> amber, LEDs off afterwards ---- */
bs_result_t bs_start_sequence(bs_seq_kind_t kind);
bool        bs_sequence_running(void);
void        bs_abort(void);             /* stop sequence / pending reading, LEDs off */

/* ---- Blank (clean water) ---- */
bool        bs_has_blank(void);
bs_result_t bs_clear_blank(void);

/* ---- Outputs, each handed out once ---- */
/* A finished reading: a single reading, or one phase of a sequence (from_sequence = true). */
bool bs_take_reading(bs_reading_t *out);
/* A finished sequence. For BS_SEQ_BLANK, d->state is BS_DET_NO_DATA and the blank is stored. */
bool bs_take_result(bs_measurement_t *m, bs_detection_t *d);
/* An error that happened inside bs_update() (e.g. BS_ERR_SENSOR_TIMEOUT), else BS_OK. */
bs_result_t bs_take_error(void);

const bs_config_t *bs_get_config(void);

#ifdef __cplusplus
}
#endif

#endif /* BS_SENSOR_H */
