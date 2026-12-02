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
 *   chl_amber  F8 / F6 under amber  chlorophyll excited through phycocyanin (cyanobacteria)
 *   chl_blue   F8 / F3 under blue   chlorophyll excited by blue (green algae fluoresce strongly)
 *   pc_amber   F7 / F6 under amber  phycocyanin band (F7 also sees some amber LED light)
 *
 * The goal is to find cyanobacteria; other algae only matter as information. Bench sessions of
 * 25-27 Nov 2026, chl_amber rise:
 *   clean water (still or shaken), aluminium, dry powder, milky water   -33 .. +12 %
 *   chlorella trace / high                                               +14 .. +51 %
 *   spirulina low .. high, spirulina + chlorella mixes                  +169 .. +304 %
 * pc_amber looked like a second proof but stops growing at high concentration (phycocyanin
 * absorbs its own light near 630 nm) and jumps with moving water, so it is reported only.
 *
 * Rule:
 *   chl_amber above its threshold (100 %)   cyano   (whatever else is in the water)
 *   else chl_blue above its threshold       algae   (no cyanobacteria signal; other algae)
 *   else                                    clear
 * chl_amber within margin_pct of its threshold: uncertain/near_threshold. Known edge case: a
 * very dense green-algae bloom also raises chl_amber a little (chlorella high: +51 %) and could
 * reach the threshold; the boat data is checked by a person, and one spot does not make a map.
 * Before deciding: too little light back (low_reflection) or the reflected light changing within
 * a phase (moving water, bubbles: moving) give uncertain.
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
    /* Set from the bench sessions of 25-27 Nov 2026 (see the top of this file). chl_amber: about
       2x the highest non-cyanobacteria value and 1.7x below the lowest spirulina value.
       chl_blue: non-fluorescent targets reached +33 % (aluminium), chlorella high +72 %.
       moving: still samples changed F3 / F6 by at most 9 % within a phase, shaken water mostly
       by 17 % to 185 %. */
    cfg->chl_amber_min_pct = 100;
    cfg->chl_blue_min_pct  = 40;
    cfg->k_sigma           = 5;
    cfg->min_refl_pct      = 25;
    cfg->margin_pct        = 10;
    cfg->moving_pct        = 15;
    cfg->moving_min_counts = 5;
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

/* sample / blank in percent; blank > 0 is guaranteed by the calibration's "weak" check. */
static int32_t refl_pct(int32_t sample, int32_t blank)
{
    return cap(div_round((int64_t)sample * 100, at_least_1(blank)));
}

/* True if the reflected light changed too much within the phase (moving water, bubbles). */
static bool moving(int32_t spread, int32_t level, const bs_detect_cfg_t *cfg)
{
    return spread > cfg->moving_min_counts
        && (int64_t)spread * 100 > (int64_t)at_least_1(level) * cfg->moving_pct;
}

void bs_detect(const bs_measurement_t *m, const bs_detect_cfg_t *cfg, const bs_cal_t *cal,
               bs_detection_t *out)
{
    int32_t mb[BS_NUM_CH], sb[BS_NUM_CH], ma[BS_NUM_CH], sa[BS_NUM_CH];
    const int32_t *db = m->diff_blue, *da = m->diff_amber;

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

    /* How much the reflected light changed within each lit phase. */
    out->move_blue  = cap(div_round((int64_t)m->spread_blue[BS_BLUE_REF_CH] * 100,
                                    at_least_1(db[BS_BLUE_REF_CH])));
    out->move_amber = cap(div_round((int64_t)m->spread_amber[BS_AMBER_REF_CH] * 100,
                                    at_least_1(da[BS_AMBER_REF_CH])));

    /* Thresholds: the configured minimum, or more where the clean-water ratio is noisy. */
    out->chl_amber_min = bs_ratio_threshold_pct(ma[BS_CHL_CHANNEL], sa[BS_CHL_CHANNEL],
                                                ma[BS_AMBER_REF_CH], sa[BS_AMBER_REF_CH],
                                                cfg->chl_amber_min_pct, cfg->k_sigma);
    out->chl_blue_min  = bs_ratio_threshold_pct(mb[BS_CHL_CHANNEL], sb[BS_CHL_CHANNEL],
                                                mb[BS_BLUE_REF_CH], sb[BS_BLUE_REF_CH],
                                                cfg->chl_blue_min_pct, cfg->k_sigma);

    /* Almost no LED light back (very dark or blocking sample): the ratios mean little. */
    if (out->refl_blue < cfg->min_refl_pct || out->refl_amber < cfg->min_refl_pct) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_LOW_REFLECTION);
        return;
    }
    /* The light path changed while the channels were read: the ratios mix two situations. */
    if (moving(m->spread_blue[BS_BLUE_REF_CH], db[BS_BLUE_REF_CH], cfg)
        || moving(m->spread_amber[BS_AMBER_REF_CH], da[BS_AMBER_REF_CH], cfg)) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_MOVING);
        return;
    }

    /* Only chl_amber decides about cyanobacteria. */
    if (near_threshold(out->chl_amber, out->chl_amber_min, cfg->margin_pct)) {
        set(out, BS_DET_UNCERTAIN, BS_REASON_NEAR_THRESHOLD);
    } else if (out->chl_amber >= out->chl_amber_min) {
        set(out, BS_DET_CYANO, BS_REASON_NONE);
    } else if (out->chl_blue >= out->chl_blue_min) {
        set(out, BS_DET_ALGAE, BS_REASON_NONE);
    } else {
        set(out, BS_DET_CLEAR, BS_REASON_NONE);
    }
}

/* ------------------------------------------------------------------ confirmation */

bool bs_needs_confirm(const bs_detection_t *d)
{
    if (d->run_state == BS_DET_CYANO) return true;
    return d->run_state == BS_DET_UNCERTAIN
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
    if (d->run_reason == BS_REASON_NEAR_THRESHOLD) return BS_VOTE_NEAR;
    return BS_VOTE_INVALID;
}

void bs_confirm_verdict(const uint8_t votes[BS_NUM_VOTES], const bs_detect_cfg_t *cfg,
                        bs_det_state_t *state, bs_det_reason_t *reason)
{
    /* The question is cyanobacteria or not: "clear" and "algae" runs agree with each other. */
    int32_t cyano = votes[BS_VOTE_CYANO];
    int32_t none  = (int32_t)votes[BS_VOTE_CLEAR] + votes[BS_VOTE_ALGAE];
    int32_t near  = votes[BS_VOTE_NEAR];
    int32_t valid = cyano + none + near;
    int32_t total = valid + votes[BS_VOTE_INVALID];
    int32_t best  = cyano;

    if (none > best) best = none;
    if (near > best) best = near;
    *state  = BS_DET_UNCERTAIN;
    *reason = BS_REASON_NONE;
    if (total == 0 || valid * 100 < total * cfg->confirm_valid_pct) {
        *reason = BS_REASON_FEW_VALID;
        return;
    }
    if (best * 100 < valid * cfg->confirm_agree_pct) {
        *reason = BS_REASON_INCONSISTENT;
        return;
    }
    if (best == cyano) {
        *state = BS_DET_CYANO;
    } else if (best == none) {
        *state = (votes[BS_VOTE_ALGAE] > votes[BS_VOTE_CLEAR]) ? BS_DET_ALGAE : BS_DET_CLEAR;
    } else {
        *reason = BS_REASON_NEAR_THRESHOLD;
    }
}

/* ------------------------------------------------------------------ names */

const char *bs_vote_name(bs_vote_t v)
{
    switch (v) {
    case BS_VOTE_CLEAR:   return "clear";
    case BS_VOTE_ALGAE:   return "algae";
    case BS_VOTE_CYANO:   return "cyano";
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
    case BS_REASON_NOT_CALIBRATED: return "not_calibrated";
    case BS_REASON_NO_CAL_POINT:   return "no_cal_point";
    case BS_REASON_LOW_REFLECTION: return "low_reflection";
    case BS_REASON_MOVING:         return "moving";
    case BS_REASON_INCONSISTENT:   return "inconsistent";
    case BS_REASON_FEW_VALID:      return "few_valid";
    default:                       return "";
    }
}

const char *bs_det_label(const bs_detection_t *d)
{
    switch (d->state) {
    case BS_DET_CLEAR:  return "No cyanobacteria signal";
    case BS_DET_ALGAE:  return "No cyanobacteria signal (other algae seen)";
    case BS_DET_CYANO:  return "Cyanobacteria likely";
    case BS_DET_CONFIRM: return "Signal seen, confirming at other LED power";
    case BS_DET_UNCERTAIN:
        switch (d->reason) {
        case BS_REASON_SATURATED:      return "Uncertain: sensor saturated";
        case BS_REASON_NEAR_THRESHOLD: return "Uncertain: too close to the cyanobacteria threshold";
        case BS_REASON_NOT_CALIBRATED: return "Uncertain: not calibrated";
        case BS_REASON_NO_CAL_POINT:   return "Uncertain: no usable calibration for this gain / duty";
        case BS_REASON_LOW_REFLECTION: return "Uncertain: too little LED light comes back from the sample";
        case BS_REASON_MOVING:         return "Uncertain: water moving during the test, keep the sample still";
        case BS_REASON_INCONSISTENT:   return "Uncertain: results differ between LED power levels";
        case BS_REASON_FEW_VALID:      return "Uncertain: too few power levels gave an answer";
        default:                       return "Uncertain";
        }
    default:
        return "No data";
    }
}
