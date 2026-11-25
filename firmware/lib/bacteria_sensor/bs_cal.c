/*
 * bs_cal.c - clean-water calibration maths (see bs_cal.h).
 *
 * Integer maths only (the ESP8266 has no floating point unit).
 */
#include "bs_cal.h"

#include <string.h>

#include "bs_detect.h"

void bs_cal_default_cfg(bs_cal_cfg_t *cfg)
{
    /* PLACEHOLDERS. To be checked with clean-water tests on the bench. */
    cfg->runs           = 5;
    cfg->max_dark_pct   = 50; /* dark Clear above half of fs: light gets into the box */
    cfg->min_led_counts = 30; /* blue must show in F3, amber in F6 */
    cfg->max_sd_pct     = 10; /* noise of the chl / pc channel ... */
    cfg->max_sd_counts  = 50; /* ... may be up to the larger of these two */
}

/* ------------------------------------------------------------------ one point */

void bs_cal_begin(bs_cal_acc_t *acc)
{
    memset(acc, 0, sizeof(*acc));
}

void bs_cal_add(bs_cal_acc_t *acc, const int32_t diff[BS_NUM_CH], bool saturated,
                uint16_t dark_clear)
{
    int i;
    if (acc->n == 255) return;
    acc->n++;
    if (saturated) acc->sat = true;
    if (dark_clear > acc->max_dark_clear) acc->max_dark_clear = dark_clear;
    for (i = 0; i < BS_NUM_CH; i++) {
        int64_t v = diff[i];
        acc->sum[i] += v;
        acc->sq[i]  += v * v;
    }
}

/* sum / n, rounded to the nearest integer (also for negative sums). */
static int32_t div_round(int64_t sum, int64_t n)
{
    if (sum >= 0) return (int32_t)((sum + n / 2) / n);
    return (int32_t)(-((-sum + n / 2) / n));
}

/* Integer square root (floor). */
static uint32_t isqrt64(uint64_t v)
{
    uint64_t r = 0;
    uint64_t bit = (uint64_t)1 << 62;
    while (bit > v) bit >>= 2;
    while (bit != 0) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)r;
}

/* Sample standard deviation from running sums. 0 with fewer than 2 runs. */
static int32_t std_dev(int64_t sum, int64_t sq, int64_t n)
{
    int64_t num;
    if (n < 2) return 0;
    /* variance = (n * sum(x^2) - sum(x)^2) / (n * (n - 1)) */
    num = n * sq - sum * sum;
    if (num <= 0) return 0;
    return (int32_t)isqrt64((uint64_t)((num + n * (n - 1) / 2) / (n * (n - 1))));
}

static int32_t abs32(int32_t v) { return v < 0 ? -v : v; }

static int16_t clamp16(int32_t v)
{
    if (v > 32767) return 32767;
    if (v < -32767) return -32767;
    return (int16_t)v;
}

/* True if the noise is larger than both the percent limit and the count limit. */
static bool too_noisy(int32_t mean, int32_t sd, const bs_cal_cfg_t *c)
{
    int64_t pct_limit = (int64_t)abs32(mean) * c->max_sd_pct / 100;
    return sd > c->max_sd_counts && sd > pct_limit;
}

bs_calpt_status_t bs_cal_finish_point(const bs_cal_acc_t *acc, const bs_cal_cfg_t *cfg,
                                      uint16_t fs, bs_led_t led, bs_cal_point_t *out)
{
    int i;
    int64_t n = acc->n;
    int led_ch = (led == BS_LED_BLUE) ? BS_CH_F3 : BS_CH_F6;               /* LED seen here */
    int sig_ch = (led == BS_LED_BLUE) ? BS_CHL_CHANNEL : BS_PC_CHANNEL;    /* signal channel */
    bs_calpt_status_t st;

    memset(out, 0, sizeof(*out));
    if (n == 0) {
        out->status = BS_CALPT_NONE;
        return BS_CALPT_NONE;
    }
    for (i = 0; i < BS_NUM_CH; i++) {
        int32_t sd = std_dev(acc->sum[i], acc->sq[i], n);
        out->mean[i] = clamp16(div_round(acc->sum[i], n));
        out->sd[i]   = (uint16_t)(sd > 65535 ? 65535 : sd);
    }

    /* Checks, most useful advice first. */
    if (acc->sat) {
        st = BS_CALPT_SATURATED;
    } else if ((int64_t)acc->max_dark_clear * 100 > (int64_t)fs * cfg->max_dark_pct) {
        st = BS_CALPT_AMBIENT;
    } else if (out->mean[led_ch] < cfg->min_led_counts) {
        st = BS_CALPT_WEAK;
    } else if (too_noisy(out->mean[sig_ch], out->sd[sig_ch], cfg)) {
        st = BS_CALPT_UNSTABLE;
    } else {
        st = BS_CALPT_OK;
    }
    out->status = (uint8_t)st;
    return st;
}

/* ------------------------------------------------------------------ whole grid */

const bs_cal_point_t *bs_cal_point(const bs_cal_t *cal, bs_led_t led, uint8_t gain_index,
                                   uint8_t duty_step)
{
    if (cal == NULL || gain_index >= BS_NUM_GAINS || duty_step >= BS_CAL_DUTY_STEPS) return NULL;
    if (led == BS_LED_BLUE)  return &cal->blue[gain_index][duty_step];
    if (led == BS_LED_AMBER) return &cal->amber[gain_index][duty_step];
    return NULL;
}

void bs_cal_summarize(const bs_cal_t *cal, bs_cal_result_t *out)
{
    int g, d, k;
    int count[2][BS_CALPT_UNSTABLE + 1];
    int sat = 0, ambient = 0, weak = 0, unstable = 0;

    memset(count, 0, sizeof(count));
    for (k = 0; k < 2; k++) {
        bs_led_t led = (k == 0) ? BS_LED_BLUE : BS_LED_AMBER;
        for (g = 0; g < BS_NUM_GAINS; g++) {
            for (d = 0; d < BS_CAL_DUTY_STEPS; d++) {
                uint8_t s = bs_cal_point(cal, led, (uint8_t)g, (uint8_t)d)->status;
                if (s <= BS_CALPT_UNSTABLE) count[k][s]++;
            }
        }
        sat      += count[k][BS_CALPT_SATURATED];
        ambient  += count[k][BS_CALPT_AMBIENT];
        weak     += count[k][BS_CALPT_WEAK];
        unstable += count[k][BS_CALPT_UNSTABLE];
    }

    out->usable_blue  = (uint8_t)count[0][BS_CALPT_OK];
    out->usable_amber = (uint8_t)count[1][BS_CALPT_OK];
    out->ok     = out->usable_blue > 0 && out->usable_amber > 0;
    out->saved  = false;
    out->reason = BS_CAL_OK;
    if (out->ok) return;

    /* Not usable: name the main problem. Light leaking in is the most useful advice. */
    if (ambient > 0) {
        out->reason = BS_CAL_AMBIENT_LIGHT;
    } else if (weak >= sat && weak >= unstable) {
        out->reason = BS_CAL_LED_NOT_SEEN;
    } else if (sat >= unstable) {
        out->reason = BS_CAL_SATURATED;
    } else {
        out->reason = BS_CAL_UNSTABLE;
    }
}

bool bs_cal_lookup(const bs_cal_t *cal, bs_led_t led, uint8_t gain_index, uint8_t duty,
                   uint16_t fs, int32_t mean[BS_NUM_CH], int32_t sd[BS_NUM_CH])
{
    const bs_cal_point_t *lo, *hi;
    uint8_t step, rem;
    int i;

    memset(mean, 0, sizeof(int32_t) * BS_NUM_CH);
    memset(sd, 0, sizeof(int32_t) * BS_NUM_CH);
    if (cal == NULL || !cal->valid || cal->fs != fs) return false;
    if (duty < BS_CAL_DUTY_PCT || duty > BS_CAL_DUTY_PCT * BS_CAL_DUTY_STEPS) return false;

    step = (uint8_t)(duty / BS_CAL_DUTY_PCT - 1);  /* grid step at or below duty */
    rem  = (uint8_t)(duty % BS_CAL_DUTY_PCT);
    lo = bs_cal_point(cal, led, gain_index, step);
    if (lo == NULL || lo->status != BS_CALPT_OK) return false;

    if (rem == 0) {
        for (i = 0; i < BS_NUM_CH; i++) {
            mean[i] = lo->mean[i];
            sd[i]   = lo->sd[i];
        }
        return true;
    }

    hi = bs_cal_point(cal, led, gain_index, (uint8_t)(step + 1));
    if (hi == NULL || hi->status != BS_CALPT_OK) return false;
    for (i = 0; i < BS_NUM_CH; i++) {
        int32_t delta = (int32_t)hi->mean[i] - (int32_t)lo->mean[i];
        mean[i] = lo->mean[i] + div_round((int64_t)delta * rem, BS_CAL_DUTY_PCT);
        sd[i]   = (hi->sd[i] > lo->sd[i]) ? hi->sd[i] : lo->sd[i];
    }
    return true;
}

bool bs_cal_matches(const bs_cal_t *cal, uint8_t gain_index, uint8_t duty_blue,
                    uint8_t duty_amber, uint16_t fs)
{
    int32_t mean[BS_NUM_CH], sd[BS_NUM_CH];
    return bs_cal_lookup(cal, BS_LED_BLUE, gain_index, duty_blue, fs, mean, sd)
        && bs_cal_lookup(cal, BS_LED_AMBER, gain_index, duty_amber, fs, mean, sd);
}

uint8_t bs_cal_best_gains(const bs_cal_t *cal, uint8_t duty, uint8_t max, uint8_t out[])
{
    uint8_t n = 0;
    int g;
    for (g = BS_NUM_GAINS - 1; g >= 0 && n < max; g--) {
        if (bs_cal_matches(cal, (uint8_t)g, duty, duty, cal->fs)) {
            out[n++] = (uint8_t)g;
        }
    }
    return n;
}

int32_t bs_cal_threshold(int32_t mean, int32_t sd, const bs_detect_cfg_t *d)
{
    int32_t t = d->min_signal;
    int32_t k = d->k_sigma * sd;
    int32_t drift = (int32_t)((int64_t)abs32(mean) * d->drift_pct / 100);
    if (k > t) t = k;
    if (drift > t) t = drift;
    return t;
}

/* ------------------------------------------------------------------ names */

const char *bs_calpt_status_name(bs_calpt_status_t s)
{
    switch (s) {
    case BS_CALPT_OK:        return "ok";
    case BS_CALPT_SATURATED: return "saturated";
    case BS_CALPT_AMBIENT:   return "ambient_light";
    case BS_CALPT_WEAK:      return "weak";
    case BS_CALPT_UNSTABLE:  return "unstable";
    default:                 return "none";
    }
}

char bs_calpt_status_letter(bs_calpt_status_t s)
{
    switch (s) {
    case BS_CALPT_OK:        return 'o';
    case BS_CALPT_SATURATED: return 's';
    case BS_CALPT_AMBIENT:   return 'a';
    case BS_CALPT_WEAK:      return 'w';
    case BS_CALPT_UNSTABLE:  return 'u';
    default:                 return '-';
    }
}

const char *bs_cal_reason_name(bs_cal_reason_t r)
{
    switch (r) {
    case BS_CAL_SATURATED:     return "saturated";
    case BS_CAL_AMBIENT_LIGHT: return "ambient_light";
    case BS_CAL_LED_NOT_SEEN:  return "led_not_seen";
    case BS_CAL_UNSTABLE:      return "unstable";
    default:                   return "";
    }
}

const char *bs_cal_reason_label(bs_cal_reason_t r)
{
    switch (r) {
    case BS_CAL_OK:            return "Calibration passed";
    case BS_CAL_SATURATED:     return "Failed: saturated at every setting. Check for light leaks or reflections";
    case BS_CAL_AMBIENT_LIGHT: return "Failed: too much light with the LEDs off. Close the lid, then calibrate again";
    case BS_CAL_LED_NOT_SEEN:  return "Failed: hardly any LED light reached the sensor. Check the LEDs and wiring";
    case BS_CAL_UNSTABLE:      return "Failed: runs too different. Let the water settle, check for bubbles, then calibrate again";
    default:                   return "?";
    }
}
