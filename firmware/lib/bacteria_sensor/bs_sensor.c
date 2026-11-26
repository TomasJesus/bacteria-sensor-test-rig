/*
 * bs_sensor.c - portable bacteria sensor module (see bs_sensor.h).
 *
 * Two small state machines, both advanced by bs_update():
 *   reader:  IDLE -> SETTLE (wait after an LED change) -> BUSY (sensor integrating) -> IDLE
 *   job:     NONE, SINGLE (one reading) or SEQ (test sequence: 4 phases x n samples)
 *
 * A SEQ job can run several sequences back to back:
 *   SAMPLE: one sequence at the user's settings. If it says "cyano" or "uncertain", a confirmation sweep
 *           follows at the same gain with both LEDs at each sweep duty (30, 50, 70, 100 %) that
 *           has usable calibration points, in two passes (the second in reverse order, so a
 *           change of the sample over time shows up as a difference between the passes). Only
 *           the LED power changes: gain scales the readings the same way, but more light is a
 *           real change for the sample. The votes of all runs give the final answer
 *           (bs_confirm_verdict).
 *   CAL:    walks the calibration grid: for every gain, for every duty step, cfg.cal.runs
 *           sequences in clean water with both LEDs at that duty. Each step gives one blue and
 *           one amber grid point. At the end the grid is checked and saved.
 *
 * All times use "now - start >= interval", which stays correct when millis() wraps.
 */
#include "bs_sensor.h"

#include <stddef.h>
#include <string.h>

#include "bs_cal.h"
#include "bs_detect.h"
#include "bs_hw.h"

/* bs_cal_t is also the record in the non-volatile store; "check" covers every byte before it. */
#define STORE_MAGIC   0x32435342UL /* "BSC2" */
#define STORE_VERSION 2

/* Compile-time check: the record must fit the store (array size -1 = error). */
typedef char store_rec_fits[(sizeof(bs_cal_t) <= BS_HW_STORE_MAX) ? 1 : -1];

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
    uint8_t  led_duty;        /* duty the lit bank is driven with right now */
    uint8_t  duty_blue;       /* user settings */
    uint8_t  duty_amber;
    uint32_t led_changed_ms;

    /* sensor */
    uint8_t  gain_index;      /* gain in the sensor now (a calibration steps through all) */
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
    uint16_t first[BS_NUM_CH];  /* first sample of the phase (for rise_*) */
    uint16_t lo[BS_NUM_CH];     /* smallest and largest sample of the phase (for spread_*) */
    uint16_t hi[BS_NUM_CH];
    uint8_t  phase_sat[BS_NUM_CH];
    bs_measurement_t meas;

    /* calibration: one table, also the flash record. Rebuilt in place while calibrating;
       an aborted or failed calibration reloads the old one from flash. */
    bs_cal_t     cal;
    bs_cal_acc_t acc_blue;    /* sums of the current grid step */
    bs_cal_acc_t acc_amber;
    uint8_t      cal_gain;    /* current grid step */
    uint8_t      cal_duty;    /* duty step index */
    uint8_t      user_gain;   /* gain to go back to after a calibration */

    /* confirmation sweep of a SAMPLE job (at the user's gain) */
    uint8_t plan_duty[BS_CONFIRM_MAX_RUNS];
    uint8_t plan_pass[BS_CONFIRM_MAX_RUNS];
    uint8_t plan_n;
    uint8_t plan_idx;         /* next run of the plan */
    uint8_t votes[BS_NUM_VOTES];

    /* outputs, handed out once */
    bool             reading_ready;
    bs_reading_t     reading_out;
    bool             result_ready;
    bs_measurement_t result_m;
    bs_detection_t   result_d;
    bool             step_ready;
    uint8_t          step_gain;
    uint8_t          step_duty;
    bool             cal_ready;
    bs_cal_result_t  cal_out;
    bs_result_t      error_out;
} s;

/* ------------------------------------------------------------------ helpers */

static uint8_t duty_of(bs_led_t led)
{
    if (led == BS_LED_BLUE)  return s.duty_blue;
    if (led == BS_LED_AMBER) return s.duty_amber;
    return 0;
}

static void apply_led(bs_led_t led, uint8_t duty)
{
    s.led = led;
    s.led_duty = (led == BS_LED_OFF) ? 0 : duty;
    bs_hw_led_write(led, s.led_duty);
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

/* ---- non-volatile store ---- */

static uint32_t fnv1a(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t h = 2166136261UL;
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619UL;
    }
    return h;
}

/* Save s.cal as it is (call with s.cal zeroed to erase). */
static bool store_write(void)
{
    if (s.cal.valid) {
        s.cal.magic   = STORE_MAGIC;
        s.cal.version = STORE_VERSION;
        s.cal.size    = (uint16_t)sizeof(s.cal);
    }
    s.cal.check = fnv1a(&s.cal, offsetof(bs_cal_t, check));
    return bs_hw_store_save(&s.cal, (uint16_t)sizeof(s.cal));
}

/* Load the stored calibration into s.cal, or leave s.cal empty if there is no good one. */
static void store_read(void)
{
    bool good = bs_hw_store_load(&s.cal, (uint16_t)sizeof(s.cal))
        && s.cal.magic == STORE_MAGIC && s.cal.version == STORE_VERSION
        && s.cal.size == sizeof(s.cal)
        && s.cal.check == fnv1a(&s.cal, offsetof(bs_cal_t, check))
        && s.cal.valid && s.cal.fs == bs_get_fs();
    if (!good) {
        memset(&s.cal, 0, sizeof(s.cal));
    }
}

/* ---- jobs ---- */

static bool calibrating(void)
{
    return s.job == JOB_SEQ && s.meas.kind == BS_SEQ_CAL;
}

/* After a calibration: back to the gain the user had set. */
static void restore_gain(void)
{
    if (s.gain_index != s.user_gain) {
        s.gain_index = s.user_gain;
        if (s.sensor_ok) {
            bs_hw_sensor_set_gain(s.gain_index);
        }
    }
}

/* A calibration stopped early: back to the user's gain and the calibration in flash. */
static void cancel_calibration(void)
{
    restore_gain();
    store_read();
}

static void sensor_failed(bs_result_t err)
{
    bool was_sequence = (s.job == JOB_SEQ);
    bool was_cal = calibrating();
    s.sensor_ok = false;
    s.error_out = err;
    s.rd  = RD_IDLE;
    s.job = JOB_NONE;
    if (was_cal) {
        cancel_calibration();
    }
    if (was_sequence) {
        apply_led(BS_LED_OFF, 0);
    }
}

static uint8_t phase_duty(bs_phase_t phase)
{
    if (PHASE_LED[phase] == BS_LED_BLUE)  return s.meas.duty_blue;
    if (PHASE_LED[phase] == BS_LED_AMBER) return s.meas.duty_amber;
    return 0;
}

static void begin_phase(void)
{
    s.samples_done = 0;
    memset(s.sum, 0, sizeof(s.sum));
    memset(s.phase_sat, 0, sizeof(s.phase_sat));
    apply_led(PHASE_LED[s.phase], phase_duty(s.phase));
    s.rd = RD_SETTLE;
}

static void hand_out_result(void)
{
    s.result_m = s.meas;
    s.result_ready = true;
}

static void end_job(void)
{
    apply_led(BS_LED_OFF, 0);
    s.job = JOB_NONE;
}

/* Start the next sequence of the same job / grid step (next sweep run or calibration run). */
static void next_sequence(void)
{
    s.meas.attempt++;
    s.meas.sat = false;
    memset(s.meas.phase_sat, 0, sizeof(s.meas.phase_sat));
    memset(s.meas.raw, 0, sizeof(s.meas.raw));
    memset(s.meas.rise_blue, 0, sizeof(s.meas.rise_blue));
    memset(s.meas.rise_amber, 0, sizeof(s.meas.rise_amber));
    memset(s.meas.spread_blue, 0, sizeof(s.meas.spread_blue));
    memset(s.meas.spread_amber, 0, sizeof(s.meas.spread_amber));
    s.phase = BS_PHASE_DARK1;
    begin_phase();
}

/* ---- calibration grid ---- */

static bool begin_cal_step(void)
{
    uint8_t duty = (uint8_t)((s.cal_duty + 1) * BS_CAL_DUTY_PCT);

    s.gain_index = s.cal_gain;
    if (!bs_hw_sensor_set_gain(s.gain_index)) {
        sensor_failed(BS_ERR_SENSOR_TIMEOUT);
        return false;
    }
    s.meas.gain_index = s.cal_gain;
    s.meas.duty_blue  = duty;
    s.meas.duty_amber = duty;
    s.meas.step       = (uint8_t)(s.cal_gain * BS_CAL_DUTY_STEPS + s.cal_duty + 1);
    s.meas.attempt    = 0; /* next_sequence() makes it 1 */
    bs_cal_begin(&s.acc_blue);
    bs_cal_begin(&s.acc_amber);
    next_sequence();
    return true;
}

static void finish_calibration(void)
{
    bs_cal_summarize(&s.cal, &s.cal_out);
    s.cal_out.saved = false;
    if (s.cal_out.ok) {
        s.cal.valid = true;
        s.cal_out.saved = store_write();
        s.gain_index = s.user_gain;
        bs_hw_sensor_set_gain(s.gain_index);
    } else {
        cancel_calibration(); /* a failed calibration keeps the old one */
    }
    s.cal_ready = true;
    end_job();
}

/* One calibration run (sequence) finished: add it, then next run / step / done. */
static void cal_run_done(void)
{
    const bs_measurement_t *m = &s.meas;
    bool sat_b = m->phase_sat[BS_PHASE_DARK1] || m->phase_sat[BS_PHASE_BLUE];
    bool sat_a = m->phase_sat[BS_PHASE_DARK2] || m->phase_sat[BS_PHASE_AMBER];
    bs_cal_point_t *pb, *pa;
    uint8_t d;

    bs_cal_add(&s.acc_blue, m->diff_blue, sat_b, m->raw[BS_PHASE_DARK1][BS_CH_CLEAR]);
    bs_cal_add(&s.acc_amber, m->diff_amber, sat_a, m->raw[BS_PHASE_DARK2][BS_CH_CLEAR]);

    /* More runs, unless both LEDs already saturate (more runs would not change that). */
    if (m->attempt < m->attempts_max && !(sat_b && sat_a)) {
        next_sequence();
        return;
    }

    pb = &s.cal.blue[s.cal_gain][s.cal_duty];
    pa = &s.cal.amber[s.cal_gain][s.cal_duty];
    bs_cal_finish_point(&s.acc_blue, &s.cfg.cal, m->fs, BS_LED_BLUE, pb);
    bs_cal_finish_point(&s.acc_amber, &s.cfg.cal, m->fs, BS_LED_AMBER, pa);
    s.step_gain  = s.cal_gain;
    s.step_duty  = s.cal_duty;
    s.step_ready = true;

    if (pb->status == BS_CALPT_SATURATED && pa->status == BS_CALPT_SATURATED) {
        /* More light saturates too: mark the rest of this gain without measuring. */
        for (d = (uint8_t)(s.cal_duty + 1); d < BS_CAL_DUTY_STEPS; d++) {
            s.cal.blue[s.cal_gain][d].status  = BS_CALPT_SATURATED;
            s.cal.amber[s.cal_gain][d].status = BS_CALPT_SATURATED;
            s.cal.blue[s.cal_gain][d].skipped  = 1;
            s.cal.amber[s.cal_gain][d].skipped = 1;
        }
        s.cal_duty = BS_CAL_DUTY_STEPS;
    } else {
        s.cal_duty++;
    }
    if (s.cal_duty >= BS_CAL_DUTY_STEPS) {
        s.cal_duty = 0;
        s.cal_gain++;
    }

    if (s.cal_gain >= BS_NUM_GAINS) {
        finish_calibration();
    } else {
        begin_cal_step();
    }
}

/* ---- confirmation sweep ---- */

/* Plan the sweep from the calibration. Returns the number of runs planned (0 = none). */
static uint8_t plan_confirm(void)
{
    const bs_detect_cfg_t *c = &s.cfg.detect;
    uint8_t one_duty[BS_CONFIRM_MAX_DUTIES];
    uint8_t n = 0, k, i, p;

    /* One pass: the sweep duties (lowest first) that are calibrated at the user's gain. */
    for (k = 0; k < c->confirm_duties; k++) {
        uint8_t d = c->confirm_duty[k];
        if (bs_cal_matches(&s.cal, s.gain_index, d, d, s.meas.fs)) {
            one_duty[n++] = d;
        }
    }
    /* Passes alternate forwards and backwards. */
    s.plan_n = 0;
    for (p = 0; p < c->confirm_passes; p++) {
        for (i = 0; i < n; i++) {
            uint8_t j = (p % 2 == 0) ? i : (uint8_t)(n - 1 - i);
            s.plan_duty[s.plan_n] = one_duty[j];
            s.plan_pass[s.plan_n] = (uint8_t)(p + 1);
            s.plan_n++;
        }
    }
    s.plan_idx = 0;
    return s.plan_n;
}

static void begin_confirm_run(void)
{
    uint8_t i = s.plan_idx++;
    s.meas.duty_blue  = s.plan_duty[i];
    s.meas.duty_amber = s.plan_duty[i];
    s.meas.pass       = s.plan_pass[i];
    next_sequence();
}

static void finish_sample(void)
{
    hand_out_result();
    end_job();
}

/* A SAMPLE sequence finished and s.result_d holds this run's own decision. */
static void sample_run_done(void)
{
    bs_detection_t *d = &s.result_d;
    s.votes[bs_vote_of(d)]++;
    memcpy(d->votes, s.votes, sizeof(d->votes));

    if (s.meas.pass == 0) {
        /* First test. Something seen: confirm it at other settings. */
        if (bs_needs_confirm(d) && plan_confirm() > 0) {
            s.meas.attempts_max = (uint8_t)(1 + s.plan_n);
            d->state  = BS_DET_CONFIRM;
            d->reason = BS_REASON_NONE;
            hand_out_result();
            begin_confirm_run();
            return;
        }
        finish_sample();
        return;
    }

    if (s.plan_idx < s.plan_n) {
        d->state  = BS_DET_CONFIRM;
        d->reason = BS_REASON_NONE;
        hand_out_result();
        begin_confirm_run();
        return;
    }
    bs_confirm_verdict(s.votes, &s.cfg.detect, &d->state, &d->reason);
    finish_sample();
}

static void finish_sequence(uint32_t now)
{
    s.meas.ms = now;
    bs_compute_diffs(&s.meas, &s.cal);

    if (s.meas.kind == BS_SEQ_CAL) {
        memset(&s.result_d, 0, sizeof(s.result_d));
        s.result_d.state = BS_DET_NO_DATA;
        hand_out_result();
        cal_run_done();
        return;
    }

    bs_detect(&s.meas, &s.cfg.detect, &s.cal, &s.result_d);
    sample_run_done();
}

static void fill_reading(bs_reading_t *r, const uint16_t ch[BS_NUM_CH], uint32_t now)
{
    int i;
    uint16_t fs = bs_get_fs();
    uint32_t limit = (uint32_t)fs * BS_SAT_PCT / 100; /* analog saturation comes first */
    for (i = 0; i < BS_NUM_CH; i++) {
        r->ch[i]  = ch[i];
        r->sat[i] = (ch[i] >= limit) ? 1 : 0;
    }
    r->led        = s.led;
    r->duty       = s.led_duty;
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
        if (s.samples_done == 0) {
            s.first[i] = s.lo[i] = s.hi[i] = ch[i];
        } else {
            if (ch[i] < s.lo[i]) s.lo[i] = ch[i];
            if (ch[i] > s.hi[i]) s.hi[i] = ch[i];
        }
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
        if (s.phase == BS_PHASE_BLUE) {
            s.meas.rise_blue[i]   = (int32_t)ch[i] - (int32_t)s.first[i];
            s.meas.spread_blue[i] = (int32_t)s.hi[i] - (int32_t)s.lo[i];
        }
        if (s.phase == BS_PHASE_AMBER) {
            s.meas.rise_amber[i]   = (int32_t)ch[i] - (int32_t)s.first[i];
            s.meas.spread_amber[i] = (int32_t)s.hi[i] - (int32_t)s.lo[i];
        }
        if (s.phase_sat[i]) {
            s.meas.sat = true;
            s.meas.phase_sat[s.phase] = true;
        }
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
    bs_cal_default_cfg(&cfg->cal);
}

bool bs_init(const bs_config_t *cfg)
{
    memset(&s, 0, sizeof(s));
    s.cfg = *cfg;
    if (s.cfg.samples_per_phase == 0) s.cfg.samples_per_phase = 1;
    if (s.cfg.detect.confirm_passes > BS_CONFIRM_MAX_PASS) s.cfg.detect.confirm_passes = BS_CONFIRM_MAX_PASS;
    if (s.cfg.detect.confirm_duties > BS_CONFIRM_MAX_DUTIES) s.cfg.detect.confirm_duties = BS_CONFIRM_MAX_DUTIES;
    if (s.cfg.cal.runs == 0) s.cfg.cal.runs = 1;
    if (s.cfg.gain_index >= BS_NUM_GAINS) s.cfg.gain_index = BS_NUM_GAINS - 1;
    s.duty_blue  = (cfg->duty_blue  > 100) ? 100 : cfg->duty_blue;
    s.duty_amber = (cfg->duty_amber > 100) ? 100 : cfg->duty_amber;
    s.gain_index = s.cfg.gain_index;
    s.rd_timeout_ms = compute_timeout_ms();

    store_read(); /* the grid covers every gain and duty, so settings stay as configured */

    apply_led(BS_LED_OFF, 0);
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
    apply_led(led, duty_of(led));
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
        apply_led(bank, duty_of(bank));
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

    if (kind != BS_SEQ_SAMPLE && kind != BS_SEQ_CAL) return BS_ERR_BAD_ARGUMENT;

    memset(&s.meas, 0, sizeof(s.meas));
    s.meas.kind       = kind;
    s.meas.gain_index = s.gain_index;
    s.meas.fs         = bs_get_fs();
    s.meas.duty_blue  = s.duty_blue;
    s.meas.duty_amber = s.duty_amber;
    s.meas.n          = s.cfg.samples_per_phase;
    s.job = JOB_SEQ; /* replaces a pending single reading */
    s.user_gain = s.gain_index;

    if (kind == BS_SEQ_CAL) {
        /* Rebuild the table in place, starting at the lowest gain and duty. */
        memset(&s.cal, 0, sizeof(s.cal));
        s.cal.runs = s.cfg.cal.runs;
        s.cal.fs   = s.meas.fs;
        s.cal_gain = 0;
        s.cal_duty = 0;
        s.meas.attempts_max = s.cfg.cal.runs;
        s.meas.steps = BS_CAL_STEPS;
        return begin_cal_step() ? BS_OK : BS_ERR_SENSOR_TIMEOUT;
    }

    s.meas.attempts_max = 1; /* more if a confirmation sweep follows */
    s.meas.attempt = 0;      /* next_sequence() makes it 1 */
    s.meas.pass    = 0;
    s.plan_n = s.plan_idx = 0;
    memset(s.votes, 0, sizeof(s.votes));
    next_sequence();
    return BS_OK;
}

bool bs_sequence_running(void) { return s.job == JOB_SEQ; }
bool bs_calibrating(void)      { return calibrating(); }

void bs_abort(void)
{
    if (calibrating()) {
        cancel_calibration();
    }
    s.job = JOB_NONE;
    s.rd  = RD_IDLE;
    apply_led(BS_LED_OFF, 0);
}

bool bs_has_calibration(void) { return s.cal.valid; }

bool bs_calibration_matches(void)
{
    return bs_cal_matches(&s.cal, s.gain_index, s.duty_blue, s.duty_amber, bs_get_fs());
}

const bs_cal_t *bs_get_calibration(void) { return &s.cal; }

bs_result_t bs_clear_calibration(void)
{
    if (s.job == JOB_SEQ) return BS_ERR_BUSY;
    if (s.cal.valid) {
        memset(&s.cal, 0, sizeof(s.cal));
        store_write(); /* record without a valid header: nothing loads at the next boot */
    }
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

bool bs_take_cal_step(uint8_t *gain_index, uint8_t *duty_step)
{
    if (!s.step_ready) return false;
    *gain_index = s.step_gain;
    *duty_step  = s.step_duty;
    s.step_ready = false;
    return true;
}

bool bs_take_calibration(bs_cal_result_t *out)
{
    if (!s.cal_ready) return false;
    *out = s.cal_out;
    s.cal_ready = false;
    return true;
}

bs_result_t bs_take_error(void)
{
    bs_result_t e = s.error_out;
    s.error_out = BS_OK;
    return e;
}

const bs_config_t *bs_get_config(void) { return &s.cfg; }
