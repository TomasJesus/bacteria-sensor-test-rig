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

/* Channels used for the two signals. First guess, see docs/PLAN.md section 4. */
#define BS_CHL_CHANNEL BS_CH_F8 /* chlorophyll-a under blue excitation */
#define BS_PC_CHANNEL  BS_CH_F7 /* phycocyanin under amber excitation */

/* ratio_pct is capped at this value (also used when chl <= 0 but pc > 0). */
#define BS_RATIO_CAP_PCT 9999

/* Placeholder settings until test data exists. */
void bs_detect_default_cfg(bs_detect_cfg_t *cfg);

/*
 * Fill diff_blue / diff_amber from m->raw, and net_* if m->kind is BS_SEQ_SAMPLE and cal
 * matches the measurement's settings. Sets m->has_net accordingly. cal may be NULL.
 */
void bs_compute_diffs(bs_measurement_t *m, const bs_cal_t *cal);

/*
 * Decide from a measurement with diffs computed. cal may be NULL (= not calibrated).
 * An amber-only signal gives BS_DET_UNCERTAIN with BS_REASON_AMBER_ONLY; the sensor module
 * turns that into BS_DET_RETEST while it still has attempts left.
 */
void bs_detect(const bs_measurement_t *m, const bs_detect_cfg_t *cfg, const bs_cal_t *cal,
               bs_detection_t *out);

/* Short names, used by the bench layer and for logging. */
const char *bs_det_state_name(bs_det_state_t s);   /* "clear", "algae", ... */
const char *bs_det_reason_name(bs_det_reason_t r); /* "saturated", ... or "" */
const char *bs_det_label(const bs_detection_t *d); /* "Cyanobacteria likely", ... */

#ifdef __cplusplus
}
#endif

#endif /* BS_DETECT_H */
