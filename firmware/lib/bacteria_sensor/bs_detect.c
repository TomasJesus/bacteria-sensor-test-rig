/*
 * bs_detect.c - analysis and detection decision.
 *
 * Why ratios (docs/PLAN.md section 4, bench log of 25 Nov 2026): about 6 % of the reflected
 * blue light shows up in F8, and part of the amber light in F7. Subtracting a clean-water blank
 * in counts left any change of reflection (other water fill, container position, a shiny or
 * absorbing sample) in the signal: an aluminium sheet was "cyanobacteria", a refill of clean
 * water drifted towards the threshold, and the result depended on gain and duty because the
 * thresholds were fixed counts. Dividing each fluorescence channel by the channel that sees the
 * LED's own reflected light cancels all of that (and gain and duty with it); fluorescence only
 * raises the fluorescence channel. Each signal is the rise of its ratio over the same ratio in
 * clean water, at the same calibration point:
 *   chl_blue   F8 / F3 under blue   chlorophyll excited by blue (green algae fluoresce strongly)
 *   chl_amber  F8 / F6 under amber  chlorophyll excited through phycocyanin (cyanobacteria);
 *                                   the cleanest signal on the bench: 0.018 for clean water,
 *                                   aluminium and dry powder, 2.7x / 7.6x for spirulina low / high
 *   pc_amber   F7 / F6 under amber  phycocyanin band (F7 also sees some amber LED light)
 *
 * Rule (class of the three on/off signals):
 *   chl_amber and pc_amber     cyano   (phycocyanin band and chlorophyll fed by it)
 *   pc_amber alone             uncertain/pc_only (F7 alone may be a colour change)
 *   chl_blue or chl_amber      algae   (chlorophyll, no phycocyanin band)
 *   nothing                    clear
 * A signal within margin_pct of its threshold makes the result uncertain/near_threshold, but
 * only if switching that signal would change the class.
 *
 * Confirmation: a first result that is not "clear" is repeated by bs_sensor.c at other LED
 * duties; bs_confirm_verdict() turns the votes of all runs into the final answer.
 *
 * Integer maths only (the ESP8266 has no floating point unit).
 */
#include "bs_detect.h"

#include <string.h>

#include "bs_cal.h"

void bs_detect_default_cfg(bs_detect_cfg_t *cfg)
{
    /* PLACEHOLDERS from one bench session (25 Nov 2026), to be checked with chlorella and
       more clean-water fills. Rises seen there:
         non-fluorescent (other water fill, aluminium, dry powder): chl_blue up to +33 %,
           chl_amber up to +12 %, pc_amber up to +28 % (against an older calibration)
         spirulina low / high: chl_blue +6 / +18 %, chl_amber +173 / +660 %, pc_amber +61 / +187 % */
    cfg->chl_blue_min_pct  = 40;
    cfg->chl_amber_min_pct = 50;
    cfg->pc_amber_min_pct  = 40;
    cfg->k_sigma           = 5;
    cfg->min_refl_pct      = 25;
    cfg->margin_pct        = 10;
    cfg->confirm_passes    = 2;   /* second pass in reverse order: shows drift over time */
    cfg->confirm_duties    = 4;
    cfg->confirm_duty[0]   = 30;  /* lower light first (light changes the cells' response) */
    cfg->confirm_duty[1]   = 50;
    cfg->confirm_duty[2]   = 70;
    cfg->confirm_duty[3]   = 100;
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

/* ------------------------------------------------------------------ ratio maths */

static int32_t cap(int64_t v)
{
    if (v > BS_RISE_CAP_PCT)  return BS_RISE_CAP_PCT;
    if (v < -BS_RISE_CAP_PCT) return -BS_RISE_CAP_PCT;
    return (int32_t)v;
}

/* a / b rounded to the nearest integer, b > 0. */
static int64_t div_round(int64_t a, int64_t b)
{
    if (a >= 0) return (a + b / 2) / b;
    return -((-a + b / 2) / b);
}

static int32_t at_least_1(int32_t v) { return v < 1 ? 1 : v; }

int32_t bs_ratio_rise_pct(int32_t num_s, int32_t den_s, int32_t num_b, int32_t den_b)
{
    /* (num_s / den_s) / (num_b / den_b) - 1, in percent, as one integer division. */
    int64_t top = (int64_t)num_s * at_least_1(den_b) * 100;
    int64_t bot = (int64_t)at_least_1(den_s) * at_least_1(num_b);
    return cap(div_round(top, bot) - 100);
}

int32_t bs_ratio_threshold_pct(int32_t num_b, int32_t num_sd, int32_t den_b, int32_t den_sd,
                               int32_t base_pct, int32_t k_sigma)
{
    /* noise = k * 100 * (num_sd / num_b + den_sd / den_b), rounded up */
    int64_t nb = at_least_1(num_b), db = at_least_1(den_b);
    int64_t top = (int64_t)(k_sigma > 0 ? k_sigma : 0) * 100
                * ((int64_t)at_least_1(num_sd) * db + (int64_t)at_least_1(den_sd) * nb);
    int64_t bot = nb * db;
    int64_t noise = (top + bot - 1) / bot;
    return cap(noise > base_pct ? noise : base_pct);
}

/* ------------------------------------------------------------------ decision */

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

typedef enum { CLS_CLEAR, CLS_ALGAE, CLS_CYANO, CLS_PC_ONLY } cls_t;

static cls_t classify(bool chl_blue, bool chl_amber, bool pc_amber)
{
    if (chl_amber && pc_amber) return CLS_CYANO;
    if (pc_amber)              return CLS_PC_ONLY;
    if (chl_amber || chl_blue) return CLS_ALGAE;
    return CLS_CLEAR;
}

/* sample / blank in percent; blank > 0 is guaranteed by the calibration's "weak" check. */
static int32_t refl_pct(int32_t sample, int32_t blank)
{
    return cap(div_round((int64_t)sample * 100, at_least_1(blank)));
}

void bs_detect(const bs_measurement_t *m, const bs_detect_cfg_t *cfg, const bs_cal_t *cal,
               bs_detection_t *out)
{
    int32_t mb[BS_NUM_CH], sb[BS_NUM_CH], ma[BS_NUM_CH], sa[BS_NUM_CH];
    const int32_t *db = m->diff_blue, *da = m->diff_amber;
    bool cb, ca, pc, near_cb, near_ca, near_pc;
    cls_t cls;

    memset(out, 0, sizeof(*out));
    out->attempt = m->attempt;

    if (m->sat) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_SATURATED);
        return;
    }
    if (cal == NULL || !cal->valid) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_NOT_CALIBRATED);
        return;
    }
    if (m->kind != BS_SEQ_SAMPLE
        || !bs_cal_lookup(cal, BS_LED_BLUE, m->gain_index, m->duty_blue, m->fs, mb, sb)
        || !bs_cal_lookup(cal, BS_LED_AMBER, m->gain_index, m->duty_amber, m->fs, ma, sa)) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_NO_CAL_POINT);
        return;
    }
    out->used_cal = true;

    /* Signals: ratio rises against clean water at exactly these settings. */
    out->refl_blue  = refl_pct(db[BS_BLUE_REF_CH], mb[BS_BLUE_REF_CH]);
    out->refl_amber = refl_pct(da[BS_AMBER_REF_CH], ma[BS_AMBER_REF_CH]);
    out->chl_blue  = bs_ratio_rise_pct(db[BS_CHL_CHANNEL], db[BS_BLUE_REF_CH],
                                       mb[BS_CHL_CHANNEL], mb[BS_BLUE_REF_CH]);
    out->chl_amber = bs_ratio_rise_pct(da[BS_CHL_CHANNEL], da[BS_AMBER_REF_CH],
                                       ma[BS_CHL_CHANNEL], ma[BS_AMBER_REF_CH]);
    out->pc_amber  = bs_ratio_rise_pct(da[BS_PC_CHANNEL], da[BS_AMBER_REF_CH],
                                       ma[BS_PC_CHANNEL], ma[BS_AMBER_REF_CH]);

    /* Thresholds: the configured minimum, or more where the clean-water ratio is noisy. */
    out->chl_blue_min  = bs_ratio_threshold_pct(mb[BS_CHL_CHANNEL], sb[BS_CHL_CHANNEL],
                                                mb[BS_BLUE_REF_CH], sb[BS_BLUE_REF_CH],
                                                cfg->chl_blue_min_pct, cfg->k_sigma);
    out->chl_amber_min = bs_ratio_threshold_pct(ma[BS_CHL_CHANNEL], sa[BS_CHL_CHANNEL],
                                                ma[BS_AMBER_REF_CH], sa[BS_AMBER_REF_CH],
                                                cfg->chl_amber_min_pct, cfg->k_sigma);
    out->pc_amber_min  = bs_ratio_threshold_pct(ma[BS_PC_CHANNEL], sa[BS_PC_CHANNEL],
                                                ma[BS_AMBER_REF_CH], sa[BS_AMBER_REF_CH],
                                                cfg->pc_amber_min_pct, cfg->k_sigma);

    /* Almost no LED light back (very dark or blocking sample): the ratios mean little. */
    if (out->refl_blue < cfg->min_refl_pct || out->refl_amber < cfg->min_refl_pct) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_LOW_REFLECTION);
        return;
    }

    cb = out->chl_blue  >= out->chl_blue_min;
    ca = out->chl_amber >= out->chl_amber_min;
    pc = out->pc_amber  >= out->pc_amber_min;
    near_cb = near_threshold(out->chl_blue,  out->chl_blue_min,  cfg->margin_pct);
    near_ca = near_threshold(out->chl_amber, out->chl_amber_min, cfg->margin_pct);
    near_pc = near_threshold(out->pc_amber,  out->pc_amber_min,  cfg->margin_pct);
    cls = classify(cb, ca, pc);

    /* Too close to call only if the other side of that threshold gives another answer. */
    if ((near_cb && classify(!cb, ca, pc) != cls)
        || (near_ca && classify(cb, !ca, pc) != cls)
        || (near_pc && classify(cb, ca, !pc) != cls)) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_NEAR_THRESHOLD);
        return;
    }
    switch (cls) {
    case CLS_CYANO:   set(out, BS_DET_CYANO, BS_REASON_NONE); break;
    case CLS_ALGAE:   set(out, BS_DET_ALGAE, BS_REASON_NONE); break;
    case CLS_PC_ONLY: set(out, BS_DET_UNCERTAIN, BS_REASON_PC_ONLY); break;
    default:          set(out, BS_DET_CLEAR, BS_REASON_NONE); break;
    }
}

/* ------------------------------------------------------------------ confirmation */

bool bs_needs_confirm(const bs_detection_t *d)
{
    return d->run_state != BS_DET_CLEAR
        && d->run_reason != BS_REASON_NOT_CALIBRATED
        && d->run_reason != BS_REASON_LOW_REFLECTION;
}

bs_vote_t bs_vote_of(const bs_detection_t *d)
{
    switch (d->run_state) {
    case BS_DET_CLEAR: return BS_VOTE_CLEAR;
    case BS_DET_ALGAE: return BS_VOTE_ALGAE;
    case BS_DET_CYANO: return BS_VOTE_CYANO;
    default: break;
    }
    if (d->run_reason == BS_REASON_PC_ONLY)        return BS_VOTE_PC_ONLY;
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
    case BS_VOTE_CLEAR:   *state = BS_DET_CLEAR; break;
    case BS_VOTE_ALGAE:   *state = BS_DET_ALGAE; break;
    case BS_VOTE_CYANO:   *state = BS_DET_CYANO; break;
    case BS_VOTE_PC_ONLY: *reason = BS_REASON_PC_ONLY; break;
    default:              *reason = BS_REASON_NEAR_THRESHOLD; break;
    }
}

/* ------------------------------------------------------------------ names */

const char *bs_vote_name(bs_vote_t v)
{
    switch (v) {
    case BS_VOTE_CLEAR:   return "clear";
    case BS_VOTE_ALGAE:   return "algae";
    case BS_VOTE_CYANO:   return "cyano";
    case BS_VOTE_PC_ONLY: return "pc_only";
    case BS_VOTE_NEAR:    return "near";
    default:              return "invalid";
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
    case BS_REASON_SATURATED:      return "saturated";
    case BS_REASON_NEAR_THRESHOLD: return "near_threshold";
    case BS_REASON_PC_ONLY:        return "pc_only";
    case BS_REASON_NOT_CALIBRATED: return "not_calibrated";
    case BS_REASON_NO_CAL_POINT:   return "no_cal_point";
    case BS_REASON_LOW_REFLECTION: return "low_reflection";
    case BS_REASON_INCONSISTENT:   return "inconsistent";
    case BS_REASON_FEW_VALID:      return "few_valid";
    default:                       return "";
    }
}

const char *bs_det_label(const bs_detection_t *d)
{
    switch (d->state) {
    case BS_DET_CLEAR:  return "No algae signal";
    case BS_DET_ALGAE:  return "Algae, not clearly cyanobacteria";
    case BS_DET_CYANO:  return "Cyanobacteria likely";
    case BS_DET_CONFIRM: return "Signal seen, confirming at other LED power";
    case BS_DET_UNCERTAIN:
        switch (d->reason) {
        case BS_REASON_SATURATED:      return "Uncertain: sensor saturated";
        case BS_REASON_NEAR_THRESHOLD: return "Uncertain: too close to a threshold";
        case BS_REASON_PC_ONLY:        return "Uncertain: phycocyanin band only (no chlorophyll signal)";
        case BS_REASON_NOT_CALIBRATED: return "Uncertain: not calibrated";
        case BS_REASON_NO_CAL_POINT:   return "Uncertain: no usable calibration for this gain / duty";
        case BS_REASON_LOW_REFLECTION: return "Uncertain: too little LED light comes back from the sample";
        case BS_REASON_INCONSISTENT:   return "Uncertain: results differ between LED power levels";
        case BS_REASON_FEW_VALID:      return "Uncertain: too few power levels gave an answer";
        default:                       return "Uncertain";
        }
    default:
        return "No data";
    }
}
