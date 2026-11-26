/*
 * bs_types.h - shared types for the portable bacteria sensor module.
 *
 * PORTABLE: plain C, no Arduino or library headers. This folder is meant to be copied into
 * the boat firmware unchanged. See docs/PLAN.md section 4.
 */
#ifndef BS_TYPES_H
#define BS_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Channels (order used everywhere, same as docs/PROTOCOL.md section 2.2) ---- */
#define BS_NUM_CH 10
enum {
    BS_CH_F1 = 0, /* 415 nm */
    BS_CH_F2,     /* 445 nm */
    BS_CH_F3,     /* 480 nm, reflected blue LED light */
    BS_CH_F4,     /* 515 nm */
    BS_CH_F5,     /* 555 nm */
    BS_CH_F6,     /* 590 nm, reflected amber LED light */
    BS_CH_F7,     /* 630 nm, phycocyanin fluorescence (+ amber LED tail) */
    BS_CH_F8,     /* 680 nm, chlorophyll-a fluorescence (+ ~6 % of the reflected blue) */
    BS_CH_CLEAR,
    BS_CH_NIR
};

/* ---- Gain steps of the AS7341 (index 0..10) ---- */
#define BS_NUM_GAINS 11

/* ---- Calibration grid: every gain x duty 10, 20, ... 100 % ---- */
#define BS_CAL_DUTY_STEPS 10
#define BS_CAL_DUTY_PCT   10   /* duty of step i is (i + 1) * BS_CAL_DUTY_PCT */
#define BS_CAL_STEPS      (BS_NUM_GAINS * BS_CAL_DUTY_STEPS)

/* ---- Saturation ----
 * A count at or above this percent of fs counts as saturated. The AS7341 stops being linear
 * before its digital full scale (analog saturation): on the bench (log of 25 Nov 2026) a reading
 * of 14920 of 18000 at 512x was ~35 % too low and no channel had reached fs. */
#define BS_SAT_PCT 75

/* ---- Confirmation sweep after a first test that saw something ----
 * Only the LED power (duty) is swept, at the user's gain: gain and duty scale the readings the
 * same way, and more light is a real change for the sample (more to absorb), more gain is not. */
#define BS_CONFIRM_MAX_DUTIES 6   /* most duties in one pass (both LEDs at the same duty) */
#define BS_CONFIRM_MAX_PASS   4   /* most passes over the sweep */
#define BS_CONFIRM_MAX_RUNS (BS_CONFIRM_MAX_DUTIES * BS_CONFIRM_MAX_PASS)

/* ---- LEDs: never both on ---- */
typedef enum {
    BS_LED_OFF = 0,
    BS_LED_BLUE,
    BS_LED_AMBER
} bs_led_t;

/* ---- Test sequence ---- */
typedef enum {
    BS_PHASE_DARK1 = 0,
    BS_PHASE_BLUE,
    BS_PHASE_DARK2,
    BS_PHASE_AMBER,
    BS_NUM_PHASES
} bs_phase_t;

typedef enum {
    BS_SEQ_SAMPLE = 0, /* normal measurement, gives a detection result (confirmed if needed) */
    BS_SEQ_CAL         /* calibration in clean water: several sequences, then a bs_cal_result_t */
} bs_seq_kind_t;

/* ---- Result codes ---- */
typedef enum {
    BS_OK = 0,
    BS_ERR_BUSY,           /* a sequence is running */
    BS_ERR_SENSOR_MISSING, /* AS7341 not available */
    BS_ERR_SENSOR_TIMEOUT, /* AS7341 did not finish a reading in time */
    BS_ERR_BAD_ARGUMENT
} bs_result_t;

/* ---- One reading of all channels ---- */
typedef struct {
    uint16_t ch[BS_NUM_CH];
    uint8_t  sat[BS_NUM_CH];  /* 1 = saturated (count >= BS_SAT_PCT % of fs) */
    bs_led_t led;             /* bank that was on */
    uint8_t  duty;            /* its duty in percent, 0 if off */
    uint8_t  gain_index;
    uint16_t fs;              /* full-scale count */
    uint32_t ms;              /* time the reading finished */
    bool     from_sequence;   /* true = part of a test sequence */
    bs_phase_t phase;         /* only valid if from_sequence */
} bs_reading_t;

/* ---- Result of one test sequence ---- */
typedef struct {
    bs_seq_kind_t kind;
    uint8_t  attempt;         /* run number: SAMPLE 1 = first test, 2.. = confirmation sweep;
                                 CAL 1..runs of this grid step */
    uint8_t  attempts_max;    /* SAMPLE: runs planned so far (grows when a sweep starts);
                                 CAL: runs per step */
    uint8_t  pass;            /* SAMPLE: 0 = first test at the user's settings, 1.. = sweep pass */
    uint8_t  step;            /* CAL only: grid step 1..steps */
    uint8_t  steps;
    uint8_t  gain_index;
    uint16_t fs;
    uint8_t  duty_blue;
    uint8_t  duty_amber;
    uint8_t  n;               /* samples averaged per phase */
    bool     sat;             /* any channel saturated in any phase */
    bool     phase_sat[BS_NUM_PHASES]; /* ... per phase */
    uint16_t raw[BS_NUM_PHASES][BS_NUM_CH];
    int32_t  diff_blue[BS_NUM_CH];   /* blue - dark1 */
    int32_t  diff_amber[BS_NUM_CH];  /* amber - dark2 */
    bool     has_net;                /* net_* valid (calibration matches, kind SAMPLE) */
    int32_t  net_blue[BS_NUM_CH];    /* diff_blue - calibration mean diff_blue */
    int32_t  net_amber[BS_NUM_CH];
    /* Last minus first sample of the lit phase, per channel. Reflection and scatter stay flat;
       live photosynthetic cells change their fluorescence in the first second of light
       (fluorescence induction), so a rise in F8 that F3 does not show points to live cells. */
    int32_t  rise_blue[BS_NUM_CH];
    int32_t  rise_amber[BS_NUM_CH];
    /* Largest minus smallest of the n samples of the blue / amber phase, per channel. A still
       sample changes its reflected light (F3, F6) by a few percent at most; moving water,
       bubbles or a shaken box change it by 15 % to over 100 % (bench log 26 Nov 2026). */
    int32_t  spread_blue[BS_NUM_CH];
    int32_t  spread_amber[BS_NUM_CH];
    uint32_t ms;
} bs_measurement_t;

/* ---- Clean-water calibration (stored in flash through bs_hw_store_*) ---- */

/* Status of one calibrated setting (gain, duty) of one LED. */
typedef enum {
    BS_CALPT_NONE = 0,     /* not measured */
    BS_CALPT_OK,           /* usable */
    BS_CALPT_SATURATED,    /* a channel saturated */
    BS_CALPT_AMBIENT,      /* dark Clear too bright: light getting into the box */
    BS_CALPT_WEAK,         /* hardly any LED light seen (F3 for blue, F6 for amber) */
    BS_CALPT_UNSTABLE      /* runs too different from each other */
} bs_calpt_status_t;

/* One setting of one LED. 16-bit values keep the table small enough for flash and RAM. */
typedef struct {
    uint8_t  status;              /* bs_calpt_status_t */
    uint8_t  skipped;             /* 1 = not measured: saturated because a lower duty was */
    int16_t  mean[BS_NUM_CH];     /* mean diff with clean water ("blank"), clamped to +-32767 */
    uint16_t sd[BS_NUM_CH];       /* run-to-run standard deviation (noise) */
} bs_cal_point_t;

/*
 * The whole calibration. This struct is also the record in the non-volatile store, so it
 * starts with a header and ends with a check value (bs_sensor.c fills them in).
 * About 9.3 kB: the module keeps exactly one copy.
 */
typedef struct {
    uint32_t magic;           /* store header */
    uint16_t version;
    uint16_t size;
    bool     valid;           /* at least one usable point per LED */
    uint8_t  runs;            /* sequences per step */
    uint16_t fs;              /* full scale the grid was taken with */
    bs_cal_point_t blue[BS_NUM_GAINS][BS_CAL_DUTY_STEPS];
    bs_cal_point_t amber[BS_NUM_GAINS][BS_CAL_DUTY_STEPS];
    uint32_t check;           /* store check value over every byte before it */
} bs_cal_t;

typedef enum {
    BS_CAL_OK = 0,
    BS_CAL_SATURATED,     /* no usable point: everything saturated */
    BS_CAL_AMBIENT_LIGHT, /* light got into the box */
    BS_CAL_LED_NOT_SEEN,  /* hardly any LED light reached the sensor */
    BS_CAL_UNSTABLE       /* runs too different from each other */
} bs_cal_reason_t;

/* Summary of a calibration, handed out once by bs_take_calibration(). */
typedef struct {
    bool            ok;
    bs_cal_reason_t reason;
    bool            saved;         /* written to the non-volatile store */
    uint8_t         usable_blue;   /* points with status OK, out of BS_CAL_STEPS */
    uint8_t         usable_amber;
} bs_cal_result_t;

/* ---- Detection ---- */
typedef enum {
    BS_DET_NO_DATA = 0,
    BS_DET_CLEAR,
    BS_DET_ALGAE,
    BS_DET_CYANO,
    BS_DET_UNCERTAIN,
    BS_DET_CONFIRM      /* not final: something was seen, the confirmation sweep is running */
} bs_det_state_t;

typedef enum {
    BS_REASON_NONE = 0,
    BS_REASON_SATURATED,       /* a channel saturated: numbers can't be trusted */
    BS_REASON_NEAR_THRESHOLD,  /* a value is within the margin of a threshold */
    BS_REASON_NOT_CALIBRATED,  /* no clean-water calibration stored */
    BS_REASON_NO_CAL_POINT,    /* calibration has no usable point for this gain / duty */
    BS_REASON_LOW_REFLECTION,  /* the sample sends back too little LED light to judge ratios */
    BS_REASON_MOVING,          /* the reflected light changed during a phase: water moving */
    BS_REASON_INCONSISTENT,    /* confirmation runs disagree */
    BS_REASON_FEW_VALID        /* too few confirmation runs gave a usable answer */
} bs_det_reason_t;

/* What one run of a test said, for the confirmation vote. */
typedef enum {
    BS_VOTE_CLEAR = 0,
    BS_VOTE_ALGAE,
    BS_VOTE_CYANO,
    BS_VOTE_NEAR,       /* too close to the cyanobacteria threshold */
    BS_VOTE_INVALID,    /* saturated, no calibration point, too little light, moving: no answer */
    BS_NUM_VOTES
} bs_vote_t;

/*
 * Detection works on RATIOS (docs/PLAN.md section 4): a fluorescence channel divided by the
 * channel that sees the LED's own reflected light, compared with the same ratio in clean water.
 * Reflection, scatter, water level and LED drift change both channels together and cancel out;
 * fluorescence only raises the fluorescence channel. Each signal is a rise in percent:
 *   chl_amber  F8 / F6 under amber  chlorophyll excited through phycocyanin: THE cyanobacteria
 *                                   signal, the only one that decides "cyano"
 *   chl_blue   F8 / F3 under blue   chlorophyll excited by blue (green algae): "algae", for
 *                                   information only
 *   pc_amber   F7 / F6 under amber  phycocyanin band: reported, not used (it stops growing at
 *                                   high concentration and moving water disturbs it)
 * Threshold of a signal: max(its *_min_pct, noise of that ratio at the calibration point).
 */
typedef struct {
    int32_t chl_amber_min_pct; /* cyanobacteria */
    int32_t chl_blue_min_pct;  /* other algae (information) */
    int32_t k_sigma;       /* noise part of a threshold, in standard deviations (at least 1 count) */
    int32_t min_refl_pct;  /* sample must send back this % of the clean-water F3 / F6 light */
    int32_t margin_pct;    /* +/- band (percent of the chl_amber threshold) that gives "uncertain" */
    int32_t moving_pct;    /* F3 or F6 spread within a phase above this % of its level ... */
    int32_t moving_min_counts; /* ... and above this many counts: water moving, no answer */
    /* Confirmation sweep: when the first test is not "clear", the test is repeated at the
       user's gain with both LEDs at each of these duties (those with usable calibration). */
    uint8_t confirm_passes;                        /* 0 = no sweep */
    uint8_t confirm_duties;                        /* entries used in confirm_duty[] */
    uint8_t confirm_duty[BS_CONFIRM_MAX_DUTIES];   /* percent, lowest first */
    int32_t confirm_valid_pct;  /* at least this share of runs must give an answer ... */
    int32_t confirm_agree_pct;  /* ... and this share of those must agree */
} bs_detect_cfg_t;

typedef struct {
    uint8_t runs;            /* sequences per grid step */
    int32_t max_dark_pct;    /* dark Clear reading above this percent of fs: ambient light */
    int32_t min_led_counts;  /* blue F3 / amber F6 diff below this: point is "weak" */
    int32_t max_sd_pct;      /* F8 (and F7 for amber) noise above this percent of its level ... */
    int32_t max_sd_counts;   /* ... and above this many counts: unstable */
} bs_cal_cfg_t;

typedef struct {
    bs_det_state_t  state;      /* reported result: CONFIRM while the sweep runs, then final */
    bs_det_reason_t reason;
    bs_det_state_t  run_state;  /* what this run alone said */
    bs_det_reason_t run_reason;
    /* Signals: rise of each ratio over clean water in percent (see bs_detect_cfg_t), and the
       thresholds used. All 0 unless used_cal. */
    int32_t chl_amber, chl_amber_min;
    int32_t chl_blue,  chl_blue_min;
    int32_t pc_amber;   /* reported only */
    int32_t refl_blue;  /* F3 under blue, percent of clean water (reflection / scatter) */
    int32_t refl_amber; /* F6 under amber, percent of clean water */
    int32_t move_blue;  /* F3 spread within the blue phase, percent of its level */
    int32_t move_amber; /* F6 spread within the amber phase, percent of its level */
    bool    used_cal;   /* a calibration point matched, so the signals above are valid */
    uint8_t attempt;    /* which run of this test (1 = first) */
    uint8_t votes[BS_NUM_VOTES]; /* runs of this test so far, by what they said */
} bs_detection_t;

/* ---- Module configuration ---- */
typedef struct {
    uint8_t  atime;           /* AS7341 ATIME */
    uint16_t astep;           /* AS7341 ASTEP */
    uint8_t  gain_index;      /* start gain, 0..10 (7 = 64x) */
    uint8_t  duty_blue;       /* start duty in percent */
    uint8_t  duty_amber;
    uint16_t settle_ms;       /* wait after switching LEDs before reading */
    uint8_t  samples_per_phase;
    bs_detect_cfg_t detect;
    bs_cal_cfg_t    cal;
} bs_config_t;

#ifdef __cplusplus
}
#endif

#endif /* BS_TYPES_H */
