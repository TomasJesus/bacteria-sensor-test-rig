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
    BS_CH_F3,     /* 480 nm, blue excitation leakage */
    BS_CH_F4,     /* 515 nm */
    BS_CH_F5,     /* 555 nm */
    BS_CH_F6,     /* 590 nm, amber excitation leakage */
    BS_CH_F7,     /* 630 nm, phycocyanin fluorescence */
    BS_CH_F8,     /* 680 nm, chlorophyll-a fluorescence */
    BS_CH_CLEAR,
    BS_CH_NIR
};

/* ---- Gain steps of the AS7341 (index 0..10) ---- */
#define BS_NUM_GAINS 11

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
    BS_SEQ_SAMPLE = 0, /* normal measurement, gives a detection result */
    BS_SEQ_BLANK       /* clean water, stored as the blank */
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
    uint8_t  sat[BS_NUM_CH];  /* 1 = saturated (count >= fs) */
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
    uint8_t  gain_index;
    uint16_t fs;
    uint8_t  duty_blue;
    uint8_t  duty_amber;
    uint8_t  n;               /* samples averaged per phase */
    bool     sat;             /* any channel saturated in any phase */
    uint16_t raw[BS_NUM_PHASES][BS_NUM_CH];
    int32_t  diff_blue[BS_NUM_CH];   /* blue - dark1 */
    int32_t  diff_amber[BS_NUM_CH];  /* amber - dark2 */
    bool     has_net;                /* net_* valid (blank stored, kind SAMPLE) */
    int32_t  net_blue[BS_NUM_CH];    /* diff_blue - blank diff_blue */
    int32_t  net_amber[BS_NUM_CH];
    uint32_t ms;
} bs_measurement_t;

/* ---- Stored clean-water blank ---- */
typedef struct {
    bool    valid;
    int32_t diff_blue[BS_NUM_CH];
    int32_t diff_amber[BS_NUM_CH];
} bs_blank_t;

/* ---- Detection ---- */
typedef enum {
    BS_DET_NO_DATA = 0,
    BS_DET_CLEAR,
    BS_DET_ALGAE,
    BS_DET_CYANO,
    BS_DET_UNCERTAIN
} bs_det_state_t;

typedef enum {
    BS_REASON_NONE = 0,
    BS_REASON_SATURATED,      /* a channel saturated: numbers can't be trusted */
    BS_REASON_NEAR_THRESHOLD, /* a value is within the margin of a threshold */
    BS_REASON_NO_CHLOROPHYLL  /* phycocyanin signal without chlorophyll: implausible */
} bs_det_reason_t;

typedef struct {
    int32_t chl_min;       /* minimum chlorophyll signal (counts) */
    int32_t pc_min;        /* minimum phycocyanin signal (counts) */
    int32_t ratio_min_pct; /* minimum pc / chl in percent for "cyano" */
    int32_t margin_pct;    /* +/- band around each threshold that gives "uncertain" */
} bs_detect_cfg_t;

typedef struct {
    bs_det_state_t  state;
    bs_det_reason_t reason;
    int32_t chl;        /* chlorophyll signal used */
    int32_t pc;         /* phycocyanin signal used */
    int32_t ratio_pct;  /* pc * 100 / chl, capped */
    bool    used_blank; /* signals came from net_* (blank subtracted) */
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
} bs_config_t;

#ifdef __cplusplus
}
#endif

#endif /* BS_TYPES_H */
