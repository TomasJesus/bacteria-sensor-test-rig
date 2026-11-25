/*
 * bs_detect.c - analysis and detection decision.
 *
 * Signals (docs/PLAN.md section 4), after subtracting the clean-water calibration:
 *   chl   = signal under blue  (channel F8): chlorophyll, all algae and cyanobacteria
 *   pc    = signal under amber (channel F7): phycocyanin, cyanobacteria only
 *   ratio = pc * 100 / chl
 * Blank and thresholds chl_min / pc_min come from the calibration grid point(s) for the test's
 * gain and duties (noise and leakage of clean water at exactly those settings).
 *
 * Rule:
 *   uncertain  saturated, not calibrated, no usable calibration point for these settings,
 *              or a value close to its threshold
 *   clear      neither signal
 *   cyano      BOTH signals, and a high enough ratio
 *   algae      blue signal, amber low (or ratio low)
 *   amber only amber signal without blue: reflection / scatter into F7, or cyanobacteria
 *              (their chlorophyll fluoresces weakly under blue). Reported as uncertain/amber_only.
 *
 * Confirmation: a first result that is not "clear" is repeated by bs_sensor.c at other gains and
 * duties; bs_confirm_verdict() turns the votes of all runs into the final answer.
 *
 * Integer maths only (the ESP8266 has no floating point unit).
 */
#include "bs_detect.h"

#include <string.h>

#include "bs_cal.h"

void bs_detect_default_cfg(bs_detect_cfg_t *cfg)
{
    /* PLACEHOLDERS. To be set from spirulina / chlorella / clean water tests. */
    cfg->min_signal    = 30;
    cfg->k_sigma       = 5;
    cfg->drift_pct     = 3;
    cfg->ratio_min_pct = 40;
    cfg->margin_pct    = 10;
    cfg->confirm_passes    = 2;   /* second pass in reverse order: shows drift over time */
    cfg->confirm_gains     = 3;
    cfg->confirm_duty[0]   = 50;  /* lower light first (light changes the cells' response) */
    cfg->confirm_duty[1]   = 100;
    cfg->confirm_valid_pct = 50;
    cfg->confirm_agree_pct = 67;
}

void bs_compute_diffs(bs_measurement_t *m, const bs_cal_t *cal)
{
    int i;
    int32_t blank_b[BS_NUM_CH], blank_a[BS_NUM_CH], sd[BS_NUM_CH];

    for (i = 0; i < BS_NUM_CH; i++) {
        m->diff_blue[i]  = (int32_t)m->raw[BS_PHASE_BLUE][i]  - (int32_t)m->raw[BS_PHASE_DARK1][i];
        m->diff_amber[i] = (int32_t)m->raw[BS_PHASE_AMBER][i] - (int32_t)m->raw[BS_PHASE_DARK2][i];
    }

    m->has_net = m->kind == BS_SEQ_SAMPLE
        && bs_cal_lookup(cal, BS_LED_BLUE, m->gain_index, m->duty_blue, m->fs, blank_b, sd)
        && bs_cal_lookup(cal, BS_LED_AMBER, m->gain_index, m->duty_amber, m->fs, blank_a, sd);
    for (i = 0; i < BS_NUM_CH; i++) {
        m->net_blue[i]  = m->has_net ? m->diff_blue[i]  - blank_b[i] : 0;
        m->net_amber[i] = m->has_net ? m->diff_amber[i] - blank_a[i] : 0;
    }
}

/* True if value is within margin_pct percent of threshold (on either side). */
static bool near_threshold(int32_t value, int32_t threshold, int32_t margin_pct)
{
    int32_t diff;
    if (threshold <= 0 || margin_pct <= 0) {
        return false;
    }
    diff = value - threshold;
    if (diff < 0) {
        diff = -diff;
    }
    /* diff / threshold < margin / 100, without division. int64 avoids overflow. */
    return (int64_t)diff * 100 < (int64_t)threshold * margin_pct;
}

static void set(bs_detection_t *out, bs_det_state_t state, bs_det_reason_t reason)
{
    out->state  = state;
    out->reason = reason;
    out->run_state  = state;
    out->run_reason = reason;
}

void bs_detect(const bs_measurement_t *m, const bs_detect_cfg_t *cfg, const bs_cal_t *cal,
               bs_detection_t *out)
{
    bool chl_on, pc_on, ratio_on;
    bool near_chl, near_pc, near_ratio;
    int32_t mean[BS_NUM_CH], sd[BS_NUM_CH];

    memset(out, 0, sizeof(*out));
    out->attempt  = m->attempt;
    out->used_cal = m->has_net;
    out->chl = m->has_net ? m->net_blue[BS_CHL_CHANNEL] : m->diff_blue[BS_CHL_CHANNEL];
    out->pc  = m->has_net ? m->net_amber[BS_PC_CHANNEL] : m->diff_amber[BS_PC_CHANNEL];

    if (out->chl > 0) {
        int64_t r = (int64_t)(out->pc > 0 ? out->pc : 0) * 100 / out->chl;
        out->ratio_pct = (r > BS_RATIO_CAP_PCT) ? BS_RATIO_CAP_PCT : (int32_t)r;
    } else {
        out->ratio_pct = (out->pc > 0) ? BS_RATIO_CAP_PCT : 0;
    }

    if (m->sat) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_SATURATED);
        return;
    }
    if (cal == NULL || !cal->valid) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_NOT_CALIBRATED);
        return;
    }
    if (!m->has_net) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_NO_CAL_POINT);
        return;
    }

    /* Thresholds from the clean-water noise and level at exactly these settings. */
    bs_cal_lookup(cal, BS_LED_BLUE, m->gain_index, m->duty_blue, m->fs, mean, sd);
    out->chl_min = bs_cal_threshold(mean[BS_CHL_CHANNEL], sd[BS_CHL_CHANNEL], cfg);
    bs_cal_lookup(cal, BS_LED_AMBER, m->gain_index, m->duty_amber, m->fs, mean, sd);
    out->pc_min  = bs_cal_threshold(mean[BS_PC_CHANNEL], sd[BS_PC_CHANNEL], cfg);

    chl_on   = out->chl >= out->chl_min;
    pc_on    = out->pc >= out->pc_min;
    ratio_on = out->ratio_pct >= cfg->ratio_min_pct;
    near_chl   = near_threshold(out->chl, out->chl_min, cfg->margin_pct);
    near_pc    = near_threshold(out->pc, out->pc_min, cfg->margin_pct);
    near_ratio = near_threshold(out->ratio_pct, cfg->ratio_min_pct, cfg->margin_pct);

    if (!chl_on && !pc_on) {
        if (near_chl || near_pc) set(out, BS_DET_UNCERTAIN, BS_REASON_NEAR_THRESHOLD);
        else                     set(out, BS_DET_CLEAR, BS_REASON_NONE);
        return;
    }

    if (pc_on && !chl_on) {
        /* Amber signal but no blue signal: most likely a reflection, not cells.
           Just below chl_min could still be real chlorophyll, so that stays "near". */
        if (near_chl) set(out, BS_DET_UNCERTAIN, BS_REASON_NEAR_THRESHOLD);
        else          set(out, BS_DET_UNCERTAIN, BS_REASON_AMBER_ONLY);
        return;
    }

    /* From here chl_on is true. Just above the minimum could also be "clear". */
    if (near_chl) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_NEAR_THRESHOLD);
        return;
    }

    if (pc_on && ratio_on) {
        /* Signal under both LEDs. */
        if (near_pc || near_ratio) set(out, BS_DET_UNCERTAIN, BS_REASON_NEAR_THRESHOLD);
        else                       set(out, BS_DET_CYANO, BS_REASON_NONE);
        return;
    }

    /* Blue signal, amber low or ratio low. */
    if ((pc_on && near_ratio) || (ratio_on && near_pc)) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_NEAR_THRESHOLD);
    } else {
        set(out, BS_DET_ALGAE, BS_REASON_NONE);
    }
}

bool bs_needs_confirm(const bs_detection_t *d)
{
    return d->run_state != BS_DET_CLEAR && d->run_reason != BS_REASON_NOT_CALIBRATED;
}

bs_vote_t bs_vote_of(const bs_detection_t *d)
{
    switch (d->run_state) {
    case BS_DET_CLEAR: return BS_VOTE_CLEAR;
    case BS_DET_ALGAE: return BS_VOTE_ALGAE;
    case BS_DET_CYANO: return BS_VOTE_CYANO;
    default: break;
    }
    if (d->run_reason == BS_REASON_AMBER_ONLY)     return BS_VOTE_AMBER_ONLY;
    if (d->run_reason == BS_REASON_NEAR_THRESHOLD) return BS_VOTE_NEAR;
    return BS_VOTE_INVALID;
}

void bs_confirm_verdict(const uint8_t votes[BS_NUM_VOTES], const bs_detect_cfg_t *cfg,
                        bs_det_state_t *state, bs_det_reason_t *reason)
{
    int32_t total = 0, valid = 0;
    int v, best = BS_VOTE_CLEAR;

    for (v = 0; v < BS_NUM_VOTES; v++) {
        total += votes[v];
        if (v != BS_VOTE_INVALID) {
            valid += votes[v];
            if (votes[v] > votes[best]) best = v;
        }
    }
    *state  = BS_DET_UNCERTAIN;
    *reason = BS_REASON_NONE;
    if (total == 0 || valid * 100 < total * cfg->confirm_valid_pct) {
        *reason = BS_REASON_FEW_VALID;
        return;
    }
    if ((int32_t)votes[best] * 100 < valid * cfg->confirm_agree_pct) {
        *reason = BS_REASON_INCONSISTENT;
        return;
    }
    switch (best) {
    case BS_VOTE_CLEAR: *state = BS_DET_CLEAR; break;
    case BS_VOTE_ALGAE: *state = BS_DET_ALGAE; break;
    case BS_VOTE_CYANO: *state = BS_DET_CYANO; break;
    case BS_VOTE_AMBER_ONLY: *reason = BS_REASON_AMBER_ONLY; break;
    default:                 *reason = BS_REASON_NEAR_THRESHOLD; break;
    }
}

const char *bs_vote_name(bs_vote_t v)
{
    switch (v) {
    case BS_VOTE_CLEAR:      return "clear";
    case BS_VOTE_ALGAE:      return "algae";
    case BS_VOTE_CYANO:      return "cyano";
    case BS_VOTE_AMBER_ONLY: return "amber_only";
    case BS_VOTE_NEAR:       return "near";
    default:                 return "invalid";
    }
}

const char *bs_det_state_name(bs_det_state_t s)
{
    switch (s) {
    case BS_DET_CLEAR:     return "clear";
    case BS_DET_ALGAE:     return "algae";
    case BS_DET_CYANO:     return "cyano";
    case BS_DET_UNCERTAIN: return "uncertain";
    case BS_DET_CONFIRM:   return "confirm";
    default:               return "no_data";
    }
}

const char *bs_det_reason_name(bs_det_reason_t r)
{
    switch (r) {
    case BS_REASON_SATURATED:        return "saturated";
    case BS_REASON_NEAR_THRESHOLD:   return "near_threshold";
    case BS_REASON_AMBER_ONLY:       return "amber_only";
    case BS_REASON_NOT_CALIBRATED:   return "not_calibrated";
    case BS_REASON_NO_CAL_POINT:     return "no_cal_point";
    case BS_REASON_INCONSISTENT:     return "inconsistent";
    case BS_REASON_FEW_VALID:        return "few_valid";
    default:                         return "";
    }
}

const char *bs_det_label(const bs_detection_t *d)
{
    switch (d->state) {
    case BS_DET_CLEAR:  return "No algae signal";
    case BS_DET_ALGAE:  return "Algae, not clearly cyanobacteria";
    case BS_DET_CYANO:  return "Cyanobacteria likely";
    case BS_DET_CONFIRM: return "Signal seen, confirming at other settings";
    case BS_DET_UNCERTAIN:
        switch (d->reason) {
        case BS_REASON_SATURATED:        return "Uncertain: sensor saturated";
        case BS_REASON_NEAR_THRESHOLD:   return "Uncertain: too close to a threshold";
        case BS_REASON_AMBER_ONLY:       return "Uncertain: amber signal only (no chlorophyll under blue)";
        case BS_REASON_NOT_CALIBRATED:   return "Uncertain: not calibrated";
        case BS_REASON_NO_CAL_POINT:     return "Uncertain: no usable calibration for this gain / duty";
        case BS_REASON_INCONSISTENT:     return "Uncertain: results differ between settings";
        case BS_REASON_FEW_VALID:        return "Uncertain: too few settings gave an answer";
        default:                         return "Uncertain";
        }
    default:
        return "No data";
    }
}
