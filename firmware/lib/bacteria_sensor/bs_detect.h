/*
 * bs_detect.h - analysis and detection decision. Pure functions: no hardware, no state.
 *
 * PORTABLE. Unit tested on the PC (test/test_detect).
 */
#ifndef BS_DETECT_H
#define BS_DETECT_H

#include "bs_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Channels of the ratios (see bs_detect_cfg_t in bs_types.h and docs/PLAN.md section 4). */
#define BS_CHL_CHANNEL  BS_CH_F8 /* chlorophyll band, under both LEDs */
#define BS_PC_CHANNEL   BS_CH_F7 /* phycocyanin band, under amber */
#define BS_BLUE_REF_CH  BS_CH_F3 /* reflected blue light: denominator under blue */
#define BS_AMBER_REF_CH BS_CH_F6 /* reflected amber light: denominator under amber */

/* Rises and thresholds are capped at +/- this many percent. */
#define BS_RISE_CAP_PCT 9999

/* Placeholder settings, first set from the bench log of 25 Nov 2026. */
void bs_detect_default_cfg(bs_detect_cfg_t *cfg);

/*
 * Fill diff_blue / diff_amber from m->raw, and net_* if m->kind is BS_SEQ_SAMPLE and cal
 * matches the measurement's settings. Sets m->has_net accordingly. cal may be NULL.
 * net_* is only reported (diagnostic); the decision uses ratios.
 */
void bs_compute_diffs(bs_measurement_t *m, const bs_cal_t *cal);

/*
 * Rise of the ratio num_s / den_s (sample) over num_b / den_b (clean water), in percent,
 * capped at +/- BS_RISE_CAP_PCT. A clean-water numerator below 1 count counts as 1.
 */
int32_t bs_ratio_rise_pct(int32_t num_s, int32_t den_s, int32_t num_b, int32_t den_b);

/*
 * Threshold for a ratio rise, in percent: the larger of base_pct and k_sigma times the
 * relative noise of the ratio in clean water (numerator and denominator noise added, each at
 * least 1 count). Low light gives a high threshold: few counts are coarse steps.
 */
int32_t bs_ratio_threshold_pct(int32_t num_b, int32_t num_sd, int32_t den_b, int32_t den_sd,
                               int32_t base_pct, int32_t k_sigma);

/*
 * Decide from a measurement with diffs computed. cal may be NULL (= not calibrated).
 * Sets state / reason and run_state / run_reason to the same result:
 *   uncertain  saturated, not calibrated, no usable calibration point, low reflection,
 *              moving water, or chl_amber within the margin of its threshold (near_threshold)
 *   cyano      chl_amber above its threshold (only this signal decides about cyanobacteria)
 *   algae      chl_blue above its threshold, chl_amber not: no cyanobacteria signal, other
 *              algae seen (information only)
 *   clear      neither
 */
void bs_detect(const bs_measurement_t *m, const bs_detect_cfg_t *cfg, const bs_cal_t *cal,
               bs_detection_t *out);

/* ---- Confirmation sweep (bs_sensor.c runs it, these decide) ---- */

/* True if a first test result should be confirmed at other duties: "cyano", or "uncertain"
   except "not calibrated" (nothing to sweep over) and "low reflection" (a property of the
   sample, more or less light does not change it). "clear" and "algae" (no cyanobacteria
   signal) need no sweep. */
bool bs_needs_confirm(const bs_detection_t *d);

/* What one run said (from run_state / run_reason). */
bs_vote_t bs_vote_of(const bs_detection_t *d);

/*
 * Final answer from the votes of all runs of a test. The question is cyanobacteria or not, so
 * CLEAR and ALGAE votes count together as "no cyanobacteria":
 *   fewer than confirm_valid_pct % of the runs gave an answer (not INVALID): uncertain/few_valid
 *   cyano, no-cyano and near: the largest has fewer than confirm_agree_pct % of the answers:
 *                                                                           uncertain/inconsistent
 *   otherwise cyano, near (uncertain/near_threshold), or no-cyano (algae if more ALGAE than
 *   CLEAR votes, else clear)
 */
void bs_confirm_verdict(const uint8_t votes[BS_NUM_VOTES], const bs_detect_cfg_t *cfg,
                        bs_det_state_t *state, bs_det_reason_t *reason);

/* Short names, used by the bench layer and for logging. */
const char *bs_det_state_name(bs_det_state_t s);   /* "clear", "algae", ... */
const char *bs_det_reason_name(bs_det_reason_t r); /* "saturated", ... or "" */
const char *bs_det_label(const bs_detection_t *d); /* "Cyanobacteria likely", ... */
const char *bs_vote_name(bs_vote_t v);             /* "clear", "algae", ..., "invalid" */

#ifdef __cplusplus
}
#endif

#endif /* BS_DETECT_H */
