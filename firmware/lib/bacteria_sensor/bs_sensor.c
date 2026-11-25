/*
 * bs_sensor.c - portable bacteria sensor module (see bs_sensor.h).
 *
 * Two small state machines, both advanced by bs_update():
 *   reader:  IDLE -> SETTLE (wait after an LED change) -> BUSY (sensor integrating) -> IDLE
 *   job:     NONE, SINGLE (one reading) or SEQ (test sequence: 4 phases x n samples)
 *
 * All times use "now - start >= interval", which stays correct when millis() wraps.
 */
#include "bs_sensor.h"

#include <string.h>

#include "bs_detect.h"
#include "bs_hw.h"

typedef enum { RD_IDLE, RD_SETTLE, RD_BUSY } rd_state_t;
typedef enum { JOB_NONE, JOB_SINGLE, JOB_SEQ } job_t;

static const char *const GAIN_NAMES[BS_NUM_GAINS] = {
    "0.5x", "1x", "2x", "4x", "8x", "16x", "32x", "64x", "128x", "256x", "512x"
};

/* Which LED is on in each phase of the test sequence. */
static const bs_led_t PHASE_LED[BS_NUM_PHASES] = {
    BS_LED_OFF, BS_LED_BLUE, BS_LED_OFF, BS_LED_AMBER
};

static struct {
    bs_config_t cfg;

    /* LEDs */
    bs_led_t led;
    uint8_t  duty_blue;
    uint8_t  duty_amber;
    uint32_t led_changed_ms;

    /* sensor */
    uint8_t  gain_index;
    bool     sensor_ok;
    rd_state_t rd;
    uint32_t rd_start_ms;
    uint32_t rd_timeout_ms;

    /* what the reader is working for */
    job_t job;

    /* test sequence in progress */
    bs_phase_t phase;
    uint8_t  samples_done;
    uint32_t sum[BS_NUM_CH];
    uint8_t  phase_sat[BS_NUM_CH];
    bs_measurement_t meas;

    bs_blank_t blank;

    /* outputs, handed out once */
    bool             reading_ready;
    bs_reading_t     reading_out;
    bool             result_ready;
    bs_measurement_t result_m;
    bs_detection_t   result_d;
    bs_result_t      error_out;
} s;

/* ------------------------------------------------------------------ helpers */

static uint8_t duty_of(bs_led_t led)
{
    if (led == BS_LED_BLUE)  return s.duty_blue;
    if (led == BS_LED_AMBER) return s.duty_amber;
    return 0;
}

static void apply_led(bs_led_t led)
{
    s.led = led;
    bs_hw_led_write(led, duty_of(led));
    s.led_changed_ms = bs_hw_millis();
}

/* If a reading is in progress, start it again so it matches the new LED / gain. */
static void restart_reading(void)
{
    if (s.rd != RD_IDLE) {
        s.rd = RD_SETTLE;
    }
}

static uint32_t compute_timeout_ms(void)
{
    /* One integration = (ATIME+1) * (ASTEP+1) * 2.78 us. A full reading needs two
       (the AS7341 reads its channels in two halves). Allow 3x that plus 100 ms. */
    uint32_t steps = (uint32_t)(s.cfg.atime + 1) * (uint32_t)(s.cfg.astep + 1);
    uint32_t one_ms = steps * 278UL / 100000UL;
    return 3UL * 2UL * one_ms + 100UL;
}

static void sensor_failed(bs_result_t err)
{
    bool was_sequence = (s.job == JOB_SEQ);
    s.sensor_ok = false;
    s.error_out = err;
    s.rd  = RD_IDLE;
    s.job = JOB_NONE;
    if (was_sequence) {
        apply_led(BS_LED_OFF);
    }
}

static void begin_phase(void)
{
    s.samples_done = 0;
    memset(s.sum, 0, sizeof(s.sum));
    memset(s.phase_sat, 0, sizeof(s.phase_sat));
    apply_led(PHASE_LED[s.phase]);
    s.rd = RD_SETTLE;
}

static void finish_sequence(uint32_t now)
{
    apply_led(BS_LED_OFF);
    s.meas.ms = now;
    bs_compute_diffs(&s.meas, &s.blank);

    if (s.meas.kind == BS_SEQ_BLANK) {
        bs_blank_from_measurement(&s.blank, &s.meas);
        memset(&s.result_d, 0, sizeof(s.result_d));
        s.result_d.state = BS_DET_NO_DATA;
    } else {
        bs_detect(&s.meas, &s.cfg.detect, &s.result_d);
    }

    s.result_m = s.meas;
    s.result_ready = true;
    s.job = JOB_NONE;
}

static void fill_reading(bs_reading_t *r, const uint16_t ch[BS_NUM_CH], uint32_t now)
{
    int i;
    uint16_t fs = bs_get_fs();
    for (i = 0; i < BS_NUM_CH; i++) {
        r->ch[i]  = ch[i];
        r->sat[i] = (ch[i] >= fs) ? 1 : 0;
    }
    r->led        = s.led;
    r->duty       = duty_of(s.led);
    r->gain_index = s.gain_index;
    r->fs         = fs;
    r->ms         = now;
    r->from_sequence = false;
    r->phase      = BS_PHASE_DARK1;
}

static void reading_done(const uint16_t ch[BS_NUM_CH], uint32_t now)
{
    bs_reading_t r;
    uint8_t n = s.cfg.samples_per_phase;
    int i;

    fill_reading(&r, ch, now);

    if (s.job == JOB_SINGLE) {
        s.reading_out   = r;
        s.reading_ready = true;
        s.job = JOB_NONE;
        return;
    }

    if (s.job != JOB_SEQ) {
        return;
    }

    for (i = 0; i < BS_NUM_CH; i++) {
        s.sum[i] += ch[i];
        if (r.sat[i]) s.phase_sat[i] = 1;
    }
    s.samples_done++;

    if (s.samples_done < n) {
        s.rd = RD_SETTLE; /* LED unchanged, so this starts at once */
        return;
    }

    /* Phase finished: store the average and report it as one reading. */
    for (i = 0; i < BS_NUM_CH; i++) {
        uint16_t avg = (uint16_t)((s.sum[i] + n / 2) / n);
        s.meas.raw[s.phase][i] = avg;
        r.ch[i]  = avg;
        r.sat[i] = s.phase_sat[i];
        if (s.phase_sat[i]) s.meas.sat = true;
    }
    r.from_sequence = true;
    r.phase = s.phase;
    s.reading_out   = r;
    s.reading_ready = true;

    if (s.phase < BS_PHASE_AMBER) {
        s.phase = (bs_phase_t)(s.phase + 1);
        begin_phase();
    } else {
        finish_sequence(now);
    }
}

/* ------------------------------------------------------------------ public */

void bs_default_config(bs_config_t *cfg)
{
    cfg->atime      = 29;   /* 30 x 600 steps x 2.78 us = ~50 ms per half reading */
    cfg->astep      = 599;
    cfg->gain_index = 7;    /* 64x */
    cfg->duty_blue  = 50;
    cfg->duty_amber = 50;
    cfg->settle_ms  = 20;
    cfg->samples_per_phase = 4;
    bs_detect_default_cfg(&cfg->detect);
}

bool bs_init(const bs_config_t *cfg)
{
    memset(&s, 0, sizeof(s));
    s.cfg = *cfg;
    if (s.cfg.samples_per_phase == 0) s.cfg.samples_per_phase = 1;
    if (s.cfg.gain_index >= BS_NUM_GAINS) s.cfg.gain_index = BS_NUM_GAINS - 1;
    s.duty_blue  = (cfg->duty_blue  > 100) ? 100 : cfg->duty_blue;
    s.duty_amber = (cfg->duty_amber > 100) ? 100 : cfg->duty_amber;
    s.gain_index = s.cfg.gain_index;
    s.rd_timeout_ms = compute_timeout_ms();

    apply_led(BS_LED_OFF);
    s.sensor_ok = bs_hw_sensor_init(s.cfg.atime, s.cfg.astep, s.gain_index);
    return s.sensor_ok;
}

void bs_update(uint32_t now_ms)
{
    uint16_t ch[BS_NUM_CH];
    int r;

    switch (s.rd) {
    case RD_IDLE:
        break;

    case RD_SETTLE:
        if ((uint32_t)(now_ms - s.led_changed_ms) < s.cfg.settle_ms) {
            break;
        }
        if (!bs_hw_sensor_start()) {
            sensor_failed(BS_ERR_SENSOR_TIMEOUT);
            break;
        }
        s.rd_start_ms = now_ms;
        s.rd = RD_BUSY;
        break;

    case RD_BUSY:
        r = bs_hw_sensor_poll(ch);
        if (r == 0) {
            if ((uint32_t)(now_ms - s.rd_start_ms) > s.rd_timeout_ms) {
                sensor_failed(BS_ERR_SENSOR_TIMEOUT);
            }
            break;
        }
        if (r < 0) {
            sensor_failed(BS_ERR_SENSOR_TIMEOUT);
            break;
        }
        s.rd = RD_IDLE;
        reading_done(ch, now_ms);
        break;
    }
}

bs_result_t bs_set_led(bs_led_t led)
{
    if (s.job == JOB_SEQ) return BS_ERR_BUSY;
    if (led != BS_LED_OFF && led != BS_LED_BLUE && led != BS_LED_AMBER) return BS_ERR_BAD_ARGUMENT;
    apply_led(led);
    restart_reading();
    return BS_OK;
}

bs_result_t bs_set_duty(bs_led_t bank, int pct)
{
    if (s.job == JOB_SEQ) return BS_ERR_BUSY;
    if (pct < 0 || pct > 100) return BS_ERR_BAD_ARGUMENT;
    if (bank == BS_LED_BLUE) {
        s.duty_blue = (uint8_t)pct;
    } else if (bank == BS_LED_AMBER) {
        s.duty_amber = (uint8_t)pct;
    } else {
        return BS_ERR_BAD_ARGUMENT;
    }
    if (s.led == bank) {
        apply_led(bank);
        restart_reading();
    }
    return BS_OK;
}

bs_led_t bs_get_led(void)            { return s.led; }
uint8_t  bs_get_duty(bs_led_t bank)  { return duty_of(bank); }

bs_result_t bs_set_gain_index(int idx)
{
    if (s.job == JOB_SEQ) return BS_ERR_BUSY;
    if (idx < 0) idx = 0;
    if (idx >= BS_NUM_GAINS) idx = BS_NUM_GAINS - 1;
    s.gain_index = (uint8_t)idx;
    if (s.sensor_ok) {
        if (!bs_hw_sensor_set_gain(s.gain_index)) {
            sensor_failed(BS_ERR_SENSOR_TIMEOUT);
            s.error_out = BS_OK; /* reported through the return value instead */
            return BS_ERR_SENSOR_TIMEOUT;
        }
        restart_reading();
    }
    return BS_OK;
}

uint8_t bs_get_gain_index(void) { return s.gain_index; }

const char *bs_gain_name(uint8_t idx)
{
    return (idx < BS_NUM_GAINS) ? GAIN_NAMES[idx] : "?";
}

uint8_t  bs_get_atime(void) { return s.cfg.atime; }
uint16_t bs_get_astep(void) { return s.cfg.astep; }

uint16_t bs_get_fs(void)
{
    uint32_t fs = (uint32_t)(s.cfg.atime + 1) * (uint32_t)(s.cfg.astep + 1);
    return (fs > 65535UL) ? 65535U : (uint16_t)fs;
}

bool bs_sensor_ok(void) { return s.sensor_ok; }

bs_result_t bs_retry_sensor(void)
{
    if (s.job == JOB_SEQ) return BS_ERR_BUSY;
    s.rd  = RD_IDLE;
    s.job = JOB_NONE;
    s.sensor_ok = bs_hw_sensor_init(s.cfg.atime, s.cfg.astep, s.gain_index);
    return s.sensor_ok ? BS_OK : BS_ERR_SENSOR_MISSING;
}

bs_result_t bs_request_reading(void)
{
    if (s.job == JOB_SEQ) return BS_ERR_BUSY;
    if (!s.sensor_ok)     return BS_ERR_SENSOR_MISSING;
    if (s.job == JOB_SINGLE) return BS_OK; /* already on its way */
    s.job = JOB_SINGLE;
    s.rd  = RD_SETTLE;
    return BS_OK;
}

bool bs_reading_pending(void) { return s.job == JOB_SINGLE; }

bs_result_t bs_start_sequence(bs_seq_kind_t kind)
{
    if (s.job == JOB_SEQ) return BS_ERR_BUSY;
    if (!s.sensor_ok)     return BS_ERR_SENSOR_MISSING;

    memset(&s.meas, 0, sizeof(s.meas));
    s.meas.kind       = kind;
    s.meas.gain_index = s.gain_index;
    s.meas.fs         = bs_get_fs();
    s.meas.duty_blue  = s.duty_blue;
    s.meas.duty_amber = s.duty_amber;
    s.meas.n          = s.cfg.samples_per_phase;

    s.job   = JOB_SEQ; /* replaces a pending single reading */
    s.phase = BS_PHASE_DARK1;
    begin_phase();
    return BS_OK;
}

bool bs_sequence_running(void) { return s.job == JOB_SEQ; }

void bs_abort(void)
{
    s.job = JOB_NONE;
    s.rd  = RD_IDLE;
    apply_led(BS_LED_OFF);
}

bool bs_has_blank(void) { return s.blank.valid; }

bs_result_t bs_clear_blank(void)
{
    if (s.job == JOB_SEQ) return BS_ERR_BUSY;
    s.blank.valid = false;
    return BS_OK;
}

bool bs_take_reading(bs_reading_t *out)
{
    if (!s.reading_ready) return false;
    *out = s.reading_out;
    s.reading_ready = false;
    return true;
}

bool bs_take_result(bs_measurement_t *m, bs_detection_t *d)
{
    if (!s.result_ready) return false;
    *m = s.result_m;
    *d = s.result_d;
    s.result_ready = false;
    return true;
}

bs_result_t bs_take_error(void)
{
    bs_result_t e = s.error_out;
    s.error_out = BS_OK;
    return e;
}

const bs_config_t *bs_get_config(void) { return &s.cfg; }
