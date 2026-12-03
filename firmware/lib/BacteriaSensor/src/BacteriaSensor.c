/*
 * BacteriaSensor.c - the easy functions of BacteriaSensor.h.
 *
 * A thin wrapper around the portable module in internal/ (bs_sensor.h: measurement sequence,
 * calibration, detection). It only translates: start / update / hand out one final answer,
 * and (section 5 of the header) copies live data and calibration details into plain structs.
 * No detection logic here.
 * Plain C, no Arduino calls (those are in internal/bs_hw_arduino.cpp), so the PC unit tests
 * can run it with a fake board.
 */
#include "BacteriaSensor.h"

#include <string.h>

#include "internal/bs_cal.h"
#include "internal/bs_detect.h"
#include "internal/bs_hw.h"
#include "internal/bs_sensor.h"

/* Safety limits for the blocking helpers (a test takes up to ~17 s, a calibration ~30 min). */
#define TEST_TIMEOUT_MS    60000UL
#define CAL_TIMEOUT_MS     (45UL * 60UL * 1000UL)
#define READING_TIMEOUT_MS 2000UL

/* The header's sizes must match the module's (array size -1 = compile error). */
typedef char sizes_match[(BACTERIA_NUM_CHANNELS == BS_NUM_CH && BACTERIA_NUM_GAINS == BS_NUM_GAINS
                          && BACTERIA_NUM_POWERS == BS_CAL_DUTY_STEPS) ? 1 : -1];

static const char *const PHASE_NAMES[BS_NUM_PHASES] = { "dark1", "blue", "dark2", "amber" };
static const char *const CHANNEL_NAMES[BS_NUM_CH] = {
    "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "Clear", "NIR"
};
static const int CHANNEL_NM[BS_NUM_CH] = { 415, 445, 480, 515, 555, 590, 630, 680, 0, 910 };

static struct {
    bool started;            /* bacteria_begin() was called */
    bool test_active;        /* a test of ours is running */
    bool result_ready;       /* result holds an answer not yet handed out */
    uint32_t test_start_ms;
    bacteria_result_t result;
    uint8_t no_answer[BS_REASON_FEW_VALID + 1]; /* runs of this test without an answer, by reason */
    bool cal_active;
    bool cal_ready;          /* a finished calibration not yet handed out */
    bool cal_passed;
    int  cal_progress;
    uint8_t test_power;      /* LED power of the first run of a test (percent) */
    bool reading_ready;      /* newest reading not yet handed out */
    bacteria_reading_t reading;
    bool run_ready;          /* newest run of a test not yet handed out */
    bacteria_run_t run;
} f;

/* 1 -> 1x (index 1), 2 -> 2x, ... 512 -> 512x (index 10). */
static uint8_t gain_index_of(int gain)
{
    uint8_t idx = 1;
    int g = 1;
    if (gain < 1) return 0; /* 0.5x */
    while (g < gain && idx < BS_NUM_GAINS - 1) {
        g *= 2;
        idx++;
    }
    return idx;
}

static bacteria_answer_t answer_of(bs_det_state_t state)
{
    if (state == BS_DET_CYANO) return BACTERIA_CYANO_FOUND;
    if (state == BS_DET_CLEAR || state == BS_DET_ALGAE) return BACTERIA_NO_CYANO;
    return BACTERIA_UNCERTAIN;
}

static bacteria_led_t led_of(bs_led_t led)
{
    if (led == BS_LED_BLUE)  return BACTERIA_LED_BLUE;
    if (led == BS_LED_AMBER) return BACTERIA_LED_AMBER;
    return BACTERIA_LED_OFF;
}

/* Both LED banks back to the test power (an LED test may have changed one). Only when no
   sequence runs (the module refuses otherwise, which is fine). */
static void restore_test_power(void)
{
    (void)bs_set_duty(BS_LED_BLUE, f.test_power);
    (void)bs_set_duty(BS_LED_AMBER, f.test_power);
}

/* Before a test or calibration: LEDs off, test power back, and drop live data left over
   from before, so bacteria_get_reading / bacteria_get_run only show the new job's data. */
static void prepare_sequence(void)
{
    (void)bs_set_led(BS_LED_OFF);
    restore_test_power();
    f.reading_ready = false;
    f.run_ready     = false;
}

static void keep_reading(const bs_reading_t *rd)
{
    bacteria_reading_t *r = &f.reading;
    int i;
    memset(r, 0, sizeof(*r));
    for (i = 0; i < BS_NUM_CH; i++) {
        r->ch[i] = rd->ch[i];
        r->saturated[i] = rd->sat[i] != 0;
    }
    r->led           = led_of(rd->led);
    r->led_power_pct = rd->duty;
    r->gain_index    = rd->gain_index;
    r->full_scale    = rd->fs;
    if (!rd->from_sequence) {
        r->source = "single";
        r->phase  = "";
    } else {
        r->source = f.cal_active ? "calibration" : "test";
        r->phase  = PHASE_NAMES[rd->phase];
    }
    r->ms = rd->ms;
    f.reading_ready = true;
}

static void keep_run(const bs_measurement_t *m, const bs_detection_t *d)
{
    bacteria_run_t *r = &f.run;
    memset(r, 0, sizeof(*r));
    r->run          = m->attempt;
    r->runs_planned = m->attempts_max;
    r->pass         = m->pass;
    r->gain_index   = m->gain_index;
    r->led_power_blue_pct  = m->duty_blue;
    r->led_power_amber_pct = m->duty_amber;
    r->saturated    = m->sat;
    memcpy(r->dark1, m->raw[BS_PHASE_DARK1], sizeof(r->dark1));
    memcpy(r->blue,  m->raw[BS_PHASE_BLUE],  sizeof(r->blue));
    memcpy(r->dark2, m->raw[BS_PHASE_DARK2], sizeof(r->dark2));
    memcpy(r->amber, m->raw[BS_PHASE_AMBER], sizeof(r->amber));
    r->answer     = answer_of(d->run_state);
    r->reason     = bs_det_reason_name(d->run_reason);
    r->calibrated = d->used_cal;
    r->cyano_signal_pct     = (int)d->chl_amber;
    r->cyano_threshold_pct  = (int)d->chl_amber_min;
    r->algae_signal_pct     = (int)d->chl_blue;
    r->algae_threshold_pct  = (int)d->chl_blue_min;
    r->pc_signal_pct        = (int)d->pc_amber;
    r->light_back_blue_pct  = (int)d->refl_blue;
    r->light_back_amber_pct = (int)d->refl_amber;
    r->moving_blue_pct      = (int)d->move_blue;
    r->moving_amber_pct     = (int)d->move_amber;
    r->ms = m->ms;
    f.run_ready = true;
}

static void answer_uncertain(const char *text, const char *reason)
{
    memset(&f.result, 0, sizeof(f.result));
    f.result.answer = BACTERIA_UNCERTAIN;
    f.result.text   = text;
    f.result.reason = reason;
    f.result.duration_ms = bs_hw_millis() - f.test_start_ms;
    f.result_ready = true;
    f.test_active  = false;
}

/* "too few runs gave an answer" says little; the most common reason of those runs says more
   (e.g. "moving"). Only the wording changes, not the answer. */
static bs_det_reason_t main_no_answer_reason(void)
{
    int i, best = BS_REASON_FEW_VALID;
    uint8_t n = 0;
    for (i = 0; i < BS_REASON_FEW_VALID; i++) {
        if (f.no_answer[i] > n) {
            n = f.no_answer[i];
            best = i;
        }
    }
    return (bs_det_reason_t)best;
}

static void answer_from(const bs_detection_t *d_in)
{
    bacteria_result_t *r = &f.result;
    bs_detection_t dd = *d_in;
    const bs_detection_t *d = &dd;
    int v;

    if (dd.state == BS_DET_UNCERTAIN && dd.reason == BS_REASON_FEW_VALID) {
        dd.reason = main_no_answer_reason();
    }

    memset(r, 0, sizeof(*r));
    r->answer = answer_of(d->state);
    r->text   = bs_det_label(d);
    r->reason = bs_det_reason_name(d->reason);
    r->other_algae = d->used_cal && d->chl_blue >= d->chl_blue_min;
    r->cyano_signal_pct    = (int)d->chl_amber;
    r->cyano_threshold_pct = (int)d->chl_amber_min;
    r->algae_signal_pct    = (int)d->chl_blue;
    r->light_back_pct      = (int)d->refl_amber;
    for (v = 0; v < BS_NUM_VOTES; v++) r->runs += d->votes[v];
    r->runs_cyano  = d->votes[BS_VOTE_CYANO];
    r->duration_ms = bs_hw_millis() - f.test_start_ms;
    f.result_ready = true;
    f.test_active  = false;
}

/* ------------------------------------------------------------------ start-up and loop */

bool bacteria_begin(void)
{
    bs_config_t cfg;

    memset(&f, 0, sizeof(f));
    bs_hw_begin();
    bs_default_config(&cfg);
    cfg.gain_index = gain_index_of(BACTERIA_GAIN);
    cfg.duty_blue  = BACTERIA_LED_POWER_PCT;
    cfg.duty_amber = BACTERIA_LED_POWER_PCT;
    f.test_power   = cfg.duty_blue;
    f.started = true;
    return bs_init(&cfg);
}

void bacteria_update(void)
{
    bs_reading_t reading;
    bs_measurement_t m;
    bs_detection_t d;
    bs_cal_result_t cal;
    uint8_t gain, duty_step;

    if (!f.started) return;
    bs_update(bs_hw_millis());

    if (bs_take_reading(&reading)) {
        keep_reading(&reading);
    }

    if (bs_take_cal_step(&gain, &duty_step)) {
        int pct = (gain * BS_CAL_DUTY_STEPS + duty_step + 1) * 100 / BS_CAL_STEPS;
        f.cal_progress = (pct > 99) ? 99 : pct;
    }
    if (bs_take_calibration(&cal)) {
        f.cal_active   = false;
        f.cal_ready    = true;
        f.cal_passed   = cal.ok && cal.saved;
        f.cal_progress = 100;
    }

    /* Each run of a test is handed out; only the last one (not CONFIRM) is the answer. */
    if (bs_take_result(&m, &d) && m.kind == BS_SEQ_SAMPLE && f.test_active) {
        keep_run(&m, &d);
        if (bs_vote_of(&d) == BS_VOTE_INVALID && d.run_reason <= BS_REASON_FEW_VALID
            && f.no_answer[d.run_reason] < 255) {
            f.no_answer[d.run_reason]++;
        }
        if (d.state != BS_DET_CONFIRM) {
            answer_from(&d);
        }
    }

    /* A job that ended without its result: the sensor stopped answering. */
    (void)bs_take_error();
    if (f.test_active && !bs_sequence_running()) {
        answer_uncertain("Uncertain: sensor not responding (check the wiring)", "sensor_error");
    }
    if (f.cal_active && !bs_calibrating()) {
        f.cal_active   = false;
        f.cal_ready    = true;
        f.cal_passed   = false;
        f.cal_progress = 100;
    }
}

/* ------------------------------------------------------------------ tests */

bool bacteria_start_test(void)
{
    if (!f.started || bs_sequence_running()) return false;

    f.result_ready  = false;
    f.test_active   = true;
    f.test_start_ms = bs_hw_millis();
    memset(f.no_answer, 0, sizeof(f.no_answer));

    if (!bs_sensor_ok() && bs_retry_sensor() != BS_OK) {
        answer_uncertain("Uncertain: sensor not responding (check the wiring)", "sensor_error");
        return true; /* the answer is ready at once */
    }
    prepare_sequence();
    if (bs_start_sequence(BS_SEQ_SAMPLE) != BS_OK) {
        answer_uncertain("Uncertain: sensor not responding (check the wiring)", "sensor_error");
    }
    return true;
}

bool bacteria_get_result(bacteria_result_t *result)
{
    if (!f.result_ready) return false;
    *result = f.result;
    f.result_ready = false;
    return true;
}

bacteria_result_t bacteria_run_test(void)
{
    bacteria_result_t r;
    uint32_t t0 = bs_hw_millis();

    memset(&r, 0, sizeof(r));
    if (!bacteria_start_test()) {
        r.answer = BACTERIA_UNCERTAIN;
        r.text   = "Uncertain: a test or calibration is already running";
        r.reason = "busy";
        return r;
    }
    while (!bacteria_get_result(&r)) {
        bacteria_update();
        bs_hw_yield();
        if ((uint32_t)(bs_hw_millis() - t0) > TEST_TIMEOUT_MS) {
            bacteria_stop();
            memset(&r, 0, sizeof(r));
            r.answer = BACTERIA_UNCERTAIN;
            r.text   = "Uncertain: the test took too long";
            r.reason = "timeout";
            r.duration_ms = bs_hw_millis() - t0;
            break;
        }
    }
    return r;
}

/* ------------------------------------------------------------------ calibration */

bool bacteria_start_calibration(void)
{
    if (!f.started || bs_sequence_running()) return false;
    if (!bs_sensor_ok() && bs_retry_sensor() != BS_OK) return false;
    prepare_sequence();
    if (bs_start_sequence(BS_SEQ_CAL) != BS_OK) return false;
    f.cal_active   = true;
    f.cal_ready    = false;
    f.cal_passed   = false;
    f.cal_progress = 0;
    return true;
}

int bacteria_calibration_progress(void)
{
    return f.cal_progress;
}

bool bacteria_get_calibration_result(bool *passed)
{
    if (!f.cal_ready) return false;
    if (passed != NULL) *passed = f.cal_passed;
    f.cal_ready = false;
    return true;
}

bool bacteria_run_calibration(void)
{
    bool passed = false;
    uint32_t t0 = bs_hw_millis();

    if (!bacteria_start_calibration()) return false;
    while (!bacteria_get_calibration_result(&passed)) {
        bacteria_update();
        bs_hw_yield();
        if ((uint32_t)(bs_hw_millis() - t0) > CAL_TIMEOUT_MS) {
            bacteria_stop();
            return false;
        }
    }
    return passed;
}

bool bacteria_is_calibrated(void)
{
    /* At the test settings (an LED test may have the LEDs at another power right now). */
    return f.started && bs_cal_matches(bs_get_calibration(), bs_get_gain_index(), f.test_power,
                                       f.test_power, bs_get_fs());
}

/* ------------------------------------------------------------------ status */

bool bacteria_is_busy(void)
{
    return f.started && bs_sequence_running();
}

void bacteria_stop(void)
{
    if (!f.started) return;
    bs_abort();
    restore_test_power();
    f.test_active  = false;
    f.cal_active   = false;
    f.cal_progress = 0;
}

bool bacteria_sensor_found(void)
{
    return f.started && bs_sensor_ok();
}

/* ------------------------------------------------------------------ advanced: names */

const char *bacteria_channel_name(int channel)
{
    return (channel >= 0 && channel < BS_NUM_CH) ? CHANNEL_NAMES[channel] : "?";
}

int bacteria_channel_nm(int channel)
{
    return (channel >= 0 && channel < BS_NUM_CH) ? CHANNEL_NM[channel] : 0;
}

const char *bacteria_gain_name(int gain_index)
{
    return (gain_index >= 0 && gain_index < BS_NUM_GAINS) ? bs_gain_name((uint8_t)gain_index) : "?";
}

/* ------------------------------------------------------------------ advanced: status */

void bacteria_get_status(bacteria_status_t *s)
{
    bs_led_t led = bs_get_led();
    memset(s, 0, sizeof(*s));
    if (!f.started) return;
    s->sensor_found         = bs_sensor_ok();
    s->busy                 = bs_sequence_running();
    s->testing              = f.test_active;
    s->calibrating          = bs_calibrating();
    s->calibration_progress = f.cal_progress;
    s->calibration_stored   = bs_has_calibration();
    s->calibration_covers   = bacteria_is_calibrated();
    s->led                  = led_of(led);
    s->led_power_pct        = (led == BS_LED_OFF) ? 0 : bs_get_duty(led);
    s->gain_index           = bs_get_gain_index();
    s->test_power_pct       = f.test_power;
    s->full_scale           = bs_get_fs();
}

/* ------------------------------------------------------------------ advanced: readings */

bool bacteria_get_reading(bacteria_reading_t *reading)
{
    if (!f.reading_ready) return false;
    *reading = f.reading;
    f.reading_ready = false;
    return true;
}

bool bacteria_read_now(void)
{
    if (!f.started || bs_sequence_running()) return false;
    return bs_request_reading() == BS_OK;
}

bool bacteria_run_reading(bacteria_reading_t *reading)
{
    uint32_t t0 = bs_hw_millis();
    f.reading_ready = false;
    if (!bacteria_read_now()) return false;
    for (;;) {
        bacteria_update();
        if (f.reading_ready && strcmp(f.reading.source, "single") == 0) {
            return bacteria_get_reading(reading);
        }
        if ((uint32_t)(bs_hw_millis() - t0) > READING_TIMEOUT_MS || !bs_sensor_ok()) {
            return false;
        }
        bs_hw_yield();
    }
}

/* ------------------------------------------------------------------ advanced: LEDs, settings */

bool bacteria_set_led(bacteria_led_t led, int power_pct)
{
    bs_led_t bank;
    if (!f.started || bs_sequence_running()) return false;
    if (power_pct < 0) power_pct = 0;
    if (power_pct > 100) power_pct = 100;

    restore_test_power();
    if (led == BACTERIA_LED_OFF) {
        return bs_set_led(BS_LED_OFF) == BS_OK;
    }
    bank = (led == BACTERIA_LED_BLUE) ? BS_LED_BLUE : BS_LED_AMBER;
    if (bs_set_duty(bank, power_pct) != BS_OK) return false;
    return bs_set_led(bank) == BS_OK;
}

bool bacteria_set_gain(int gain_index)
{
    if (!f.started || bs_sequence_running()) return false;
    if (gain_index < 0 || gain_index >= BS_NUM_GAINS) return false;
    return bs_set_gain_index(gain_index) == BS_OK;
}

bool bacteria_set_test_power(int power_pct)
{
    if (!f.started || bs_sequence_running()) return false;
    if (power_pct < 10 || power_pct > 100) return false;
    f.test_power = (uint8_t)power_pct;
    if (bs_get_led() == BS_LED_OFF) restore_test_power();
    return true;
}

/* ------------------------------------------------------------------ advanced: runs */

bool bacteria_get_run(bacteria_run_t *run)
{
    if (!f.run_ready) return false;
    *run = f.run;
    f.run_ready = false;
    return true;
}

/* ------------------------------------------------------------------ advanced: calibration */

void bacteria_get_calibration_summary(bacteria_cal_summary_t *summary)
{
    const bs_cal_t *cal = bs_get_calibration();
    bs_cal_result_t r;
    int g, d;

    memset(summary, 0, sizeof(*summary));
    if (!f.started) return;
    summary->stored = bs_has_calibration();
    bs_cal_summarize(cal, &r);
    summary->usable_blue  = r.usable_blue;
    summary->usable_amber = r.usable_amber;
    for (g = 0; g < BS_NUM_GAINS; g++) {
        for (d = 0; d < BS_CAL_DUTY_STEPS; d++) {
            summary->blue[g][d] = bs_calpt_status_letter(
                (bs_calpt_status_t)bs_cal_point(cal, BS_LED_BLUE, (uint8_t)g, (uint8_t)d)->status);
            summary->amber[g][d] = bs_calpt_status_letter(
                (bs_calpt_status_t)bs_cal_point(cal, BS_LED_AMBER, (uint8_t)g, (uint8_t)d)->status);
        }
        summary->blue[g][BS_CAL_DUTY_STEPS]  = '\0';
        summary->amber[g][BS_CAL_DUTY_STEPS] = '\0';
    }
}

bool bacteria_get_calibration_point(bacteria_led_t led, int gain_index, int power_pct,
                                    bacteria_cal_point_t *point)
{
    const bs_detect_cfg_t *dc;
    const bs_cal_point_t *p;
    bs_led_t bank;
    int ref, base;

    memset(point, 0, sizeof(*point));
    if (!f.started || led == BACTERIA_LED_OFF) return false;
    if (gain_index < 0 || gain_index >= BS_NUM_GAINS) return false;
    if (power_pct < BS_CAL_DUTY_PCT || power_pct > BS_CAL_DUTY_PCT * BS_CAL_DUTY_STEPS
        || power_pct % BS_CAL_DUTY_PCT != 0) return false;

    bank = (led == BACTERIA_LED_BLUE) ? BS_LED_BLUE : BS_LED_AMBER;
    p = bs_cal_point(bs_get_calibration(), bank, (uint8_t)gain_index,
                     (uint8_t)(power_pct / BS_CAL_DUTY_PCT - 1));
    if (p == NULL) return false;

    point->status = bs_calpt_status_name((bs_calpt_status_t)p->status);
    memcpy(point->blank, p->mean, sizeof(point->blank));
    memcpy(point->noise, p->sd, sizeof(point->noise));
    if (p->status == BS_CALPT_OK) {
        /* Same threshold the detection uses for the chlorophyll band of this LED. */
        dc   = &bs_get_config()->detect;
        ref  = (bank == BS_LED_BLUE) ? BS_BLUE_REF_CH : BS_AMBER_REF_CH;
        base = (bank == BS_LED_BLUE) ? dc->chl_blue_min_pct : dc->chl_amber_min_pct;
        point->threshold_pct = (int)bs_ratio_threshold_pct(p->mean[BS_CHL_CHANNEL],
            p->sd[BS_CHL_CHANNEL], p->mean[ref], p->sd[ref], base, dc->k_sigma);
    }
    return true;
}

bool bacteria_clear_calibration(void)
{
    if (!f.started || bs_sequence_running()) return false;
    return bs_clear_calibration() == BS_OK;
}
