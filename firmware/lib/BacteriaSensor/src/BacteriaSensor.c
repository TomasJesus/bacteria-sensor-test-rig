/*
 * BacteriaSensor.c - the easy functions of BacteriaSensor.h.
 *
 * A thin wrapper around the portable module in internal/ (bs_sensor.h: measurement sequence,
 * calibration, detection). It only translates: start / update / hand out one final answer.
 * Plain C, no Arduino calls (those are in internal/bs_hw_arduino.cpp), so the PC unit tests
 * can run it with a fake board.
 */
#include "BacteriaSensor.h"

#include <string.h>

#include "internal/bs_detect.h"
#include "internal/bs_hw.h"
#include "internal/bs_sensor.h"

/* Safety limits for the blocking helpers (a test takes up to ~17 s, a calibration ~17 min). */
#define TEST_TIMEOUT_MS 60000UL
#define CAL_TIMEOUT_MS  (45UL * 60UL * 1000UL)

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
    if (d->state == BS_DET_CYANO) {
        r->answer = BACTERIA_CYANO_FOUND;
    } else if (d->state == BS_DET_CLEAR || d->state == BS_DET_ALGAE) {
        r->answer = BACTERIA_NO_CYANO;
    } else {
        r->answer = BACTERIA_UNCERTAIN;
    }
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

    (void)bs_take_reading(&reading); /* single phase readings: not needed here */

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
    return f.started && bs_calibration_matches();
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
    f.test_active  = false;
    f.cal_active   = false;
    f.cal_progress = 0;
}

bool bacteria_sensor_found(void)
{
    return f.started && bs_sensor_ok();
}
