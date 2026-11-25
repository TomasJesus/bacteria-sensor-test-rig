/*
 * bs_detect.c - analysis and detection decision.
 *
 * The rule (docs/PLAN.md section 4), with placeholder thresholds:
 *   chl   = chlorophyll signal = net (or diff) under blue,  channel F8
 *   pc    = phycocyanin signal = net (or diff) under amber, channel F7
 *   ratio = pc * 100 / chl
 *
 *   uncertain  if any channel saturated, or a value is close to its threshold
 *   clear      if chl and pc are both below their minimums
 *   cyano      if pc is above its minimum and ratio is above its minimum
 *   algae      if chl is above its minimum and the ratio is low
 *
 * Integer maths only (the ESP8266 has no floating point unit).
 */
#include "bs_detect.h"

#include <string.h>

void bs_detect_default_cfg(bs_detect_cfg_t *cfg)
{
    /* PLACEHOLDERS. To be set from spirulina / chlorella / clean water tests. */
    cfg->chl_min       = 200;
    cfg->pc_min        = 200;
    cfg->ratio_min_pct = 40;
    cfg->margin_pct    = 10;
}

void bs_compute_diffs(bs_measurement_t *m, const bs_blank_t *blank)
{
    int i;
    for (i = 0; i < BS_NUM_CH; i++) {
        m->diff_blue[i]  = (int32_t)m->raw[BS_PHASE_BLUE][i]  - (int32_t)m->raw[BS_PHASE_DARK1][i];
        m->diff_amber[i] = (int32_t)m->raw[BS_PHASE_AMBER][i] - (int32_t)m->raw[BS_PHASE_DARK2][i];
    }

    m->has_net = (blank != NULL && blank->valid && m->kind == BS_SEQ_SAMPLE);
    for (i = 0; i < BS_NUM_CH; i++) {
        if (m->has_net) {
            m->net_blue[i]  = m->diff_blue[i]  - blank->diff_blue[i];
            m->net_amber[i] = m->diff_amber[i] - blank->diff_amber[i];
        } else {
            m->net_blue[i]  = 0;
            m->net_amber[i] = 0;
        }
    }
}

void bs_blank_from_measurement(bs_blank_t *blank, const bs_measurement_t *m)
{
    memcpy(blank->diff_blue, m->diff_blue, sizeof(blank->diff_blue));
    memcpy(blank->diff_amber, m->diff_amber, sizeof(blank->diff_amber));
    blank->valid = true;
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

void bs_detect(const bs_measurement_t *m, const bs_detect_cfg_t *cfg, bs_detection_t *out)
{
    bool chl_on, pc_on, ratio_on;
    bool near_chl, near_pc, near_ratio;

    out->used_blank = m->has_net;
    out->chl = m->has_net ? m->net_blue[BS_CHL_CHANNEL] : m->diff_blue[BS_CHL_CHANNEL];
    out->pc  = m->has_net ? m->net_amber[BS_PC_CHANNEL] : m->diff_amber[BS_PC_CHANNEL];

    if (out->chl > 0) {
        int64_t r = (int64_t)(out->pc > 0 ? out->pc : 0) * 100 / out->chl;
        out->ratio_pct = (r > BS_RATIO_CAP_PCT) ? BS_RATIO_CAP_PCT : (int32_t)r;
    } else {
        out->ratio_pct = (out->pc > 0) ? BS_RATIO_CAP_PCT : 0;
    }

    out->reason = BS_REASON_NONE;

    if (m->sat) {
        out->state  = BS_DET_UNCERTAIN;
        out->reason = BS_REASON_SATURATED;
        return;
    }

    chl_on   = out->chl >= cfg->chl_min;
    pc_on    = out->pc >= cfg->pc_min;
    ratio_on = out->ratio_pct >= cfg->ratio_min_pct;
    near_chl   = near_threshold(out->chl, cfg->chl_min, cfg->margin_pct);
    near_pc    = near_threshold(out->pc, cfg->pc_min, cfg->margin_pct);
    near_ratio = near_threshold(out->ratio_pct, cfg->ratio_min_pct, cfg->margin_pct);

    if (!chl_on && !pc_on) {
        if (near_chl || near_pc) {
            out->state  = BS_DET_UNCERTAIN;
            out->reason = BS_REASON_NEAR_THRESHOLD;
        } else {
            out->state = BS_DET_CLEAR;
        }
        return;
    }

    if (pc_on && !chl_on) {
        /* Phycocyanin without chlorophyll does not happen in real cells. */
        out->state  = BS_DET_UNCERTAIN;
        out->reason = near_chl ? BS_REASON_NEAR_THRESHOLD : BS_REASON_NO_CHLOROPHYLL;
        return;
    }

    /* From here chl_on is true. Just above the minimum could also be "clear". */
    if (near_chl) {
        out->state  = BS_DET_UNCERTAIN;
        out->reason = BS_REASON_NEAR_THRESHOLD;
        return;
    }

    if (pc_on && ratio_on) {
        if (near_pc || near_ratio) {
            out->state  = BS_DET_UNCERTAIN;
            out->reason = BS_REASON_NEAR_THRESHOLD;
        } else {
            out->state = BS_DET_CYANO;
        }
        return;
    }

    /* Chlorophyll present, phycocyanin low or ratio low. */
    if ((pc_on && near_ratio) || (ratio_on && near_pc)) {
        out->state  = BS_DET_UNCERTAIN;
        out->reason = BS_REASON_NEAR_THRESHOLD;
    } else {
        out->state = BS_DET_ALGAE;
    }
}

const char *bs_det_state_name(bs_det_state_t s)
{
    switch (s) {
    case BS_DET_CLEAR:     return "clear";
    case BS_DET_ALGAE:     return "algae";
    case BS_DET_CYANO:     return "cyano";
    case BS_DET_UNCERTAIN: return "uncertain";
    default:               return "no_data";
    }
}

const char *bs_det_state_label(bs_det_state_t s)
{
    switch (s) {
    case BS_DET_CLEAR:     return "No algae signal";
    case BS_DET_ALGAE:     return "Algae, not clearly cyanobacteria";
    case BS_DET_CYANO:     return "Cyanobacteria likely";
    case BS_DET_UNCERTAIN: return "Uncertain";
    default:               return "No data";
    }
}

const char *bs_det_reason_name(bs_det_reason_t r)
{
    switch (r) {
    case BS_REASON_SATURATED:      return "saturated";
    case BS_REASON_NEAR_THRESHOLD: return "near_threshold";
    case BS_REASON_NO_CHLOROPHYLL: return "no_chlorophyll";
    default:                       return "";
    }
}
