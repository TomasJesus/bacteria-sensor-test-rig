/*
 * bs_cal.h - clean-water calibration maths. Pure functions: no hardware, no state.
 *
 * PORTABLE. Unit tested on the PC (test/test_detect).
 *
 * The calibration is a grid: every gain x duty 10..100 % (BS_CAL_DUTY_STEPS), separately for
 * the blue and the amber LED. For each grid point, several runs in clean water give the mean
 * diff per channel (the "blank": excitation light that leaks or reflects into each channel)
 * and the run-to-run noise. Detection thresholds are worked out from those when needed.
 *
 *   per point:  bs_cal_begin(&acc);
 *               for each run: bs_cal_add(&acc, diff, saturated, dark_clear);
 *               status = bs_cal_finish_point(&acc, &cfg, fs, led, &point);
 *   at the end: bs_cal_summarize(&cal, &result);
 *   when used:  bs_cal_lookup(&cal, led, gain, duty, fs, mean, sd);
 */
#ifndef BS_CAL_H
#define BS_CAL_H

#include "bs_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Running sums over the runs of one grid point of one LED. */
typedef struct {
    uint8_t  n;               /* runs added */
    bool     sat;             /* any run saturated (lit or its dark phase) */
    uint16_t max_dark_clear;  /* brightest dark Clear reading seen */
    int64_t  sum[BS_NUM_CH];
    int64_t  sq[BS_NUM_CH];   /* sum of squares, for the standard deviation */
} bs_cal_acc_t;

/* Starting values (placeholders until tested, see docs/PLAN.md section 4). */
void bs_cal_default_cfg(bs_cal_cfg_t *cfg);

/* ---- one grid point ---- */
void bs_cal_begin(bs_cal_acc_t *acc);
void bs_cal_add(bs_cal_acc_t *acc, const int32_t diff[BS_NUM_CH], bool saturated,
                uint16_t dark_clear);
/* Fill *out with mean, noise and status. led (BLUE or AMBER) picks the checked channels. */
bs_calpt_status_t bs_cal_finish_point(const bs_cal_acc_t *acc, const bs_cal_cfg_t *cfg,
                                      uint16_t fs, bs_led_t led, bs_cal_point_t *out);

/* ---- whole grid ---- */
/* Count usable points; ok = at least one per LED; reason = the main problem otherwise. */
void bs_cal_summarize(const bs_cal_t *cal, bs_cal_result_t *out);

/* The point of one LED at (gain index, duty step index), or NULL if out of range. */
const bs_cal_point_t *bs_cal_point(const bs_cal_t *cal, bs_led_t led, uint8_t gain_index,
                                   uint8_t duty_step);

/*
 * Blank and noise for one LED at any gain and duty. A duty between two grid steps uses both
 * neighbours: mean interpolated linearly, the larger noise. Returns false (mean / sd zeroed)
 * if cal is not valid, fs differs, duty < 10 % or a needed point is not usable.
 */
bool bs_cal_lookup(const bs_cal_t *cal, bs_led_t led, uint8_t gain_index, uint8_t duty,
                   uint16_t fs, int32_t mean[BS_NUM_CH], int32_t sd[BS_NUM_CH]);

/* True if both LEDs have a usable lookup at these settings. */
bool bs_cal_matches(const bs_cal_t *cal, uint8_t gain_index, uint8_t duty_blue,
                    uint8_t duty_amber, uint16_t fs);

/* The most sensitive gains (highest first, at most max) where both LEDs have a usable lookup
   at this duty. Used to plan the confirmation sweep. Returns how many were written to out. */
uint8_t bs_cal_best_gains(const bs_cal_t *cal, uint8_t duty, uint8_t max, uint8_t out[]);

/* Detection threshold for a signal with this clean-water mean and noise:
   max(min_signal, k_sigma * sd, drift_pct % of |mean|). */
int32_t bs_cal_threshold(int32_t mean, int32_t sd, const bs_detect_cfg_t *d);

const char *bs_calpt_status_name(bs_calpt_status_t s);  /* "ok", "saturated", ... */
char        bs_calpt_status_letter(bs_calpt_status_t s); /* 'o', 's', 'a', 'w', 'u', '-' */
const char *bs_cal_reason_name(bs_cal_reason_t r);       /* "saturated", ... or "" */
const char *bs_cal_reason_label(bs_cal_reason_t r);      /* what happened and what to do */

#ifdef __cplusplus
}
#endif

#endif /* BS_CAL_H */
