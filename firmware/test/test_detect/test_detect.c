/* Unit tests for lib/bacteria_sensor/bs_detect.c and bs_cal.c. Run: pio test -e native -f test_detect */
#include <string.h>
#include <unity.h>

#include "BacteriaSensor.h" /* makes PlatformIO link the library */
#include "bs_cal.h"
#include "bs_detect.h"

#define FS 18000
#define GAIN 7          /* 64x */
#define DUTY 50
#define DUTY_STEP 4     /* 50 % */

static bs_detect_cfg_t cfg;  /* defaults: chl_amber 100 % (cyano), chl_blue 40 % (algae) */
static bs_cal_cfg_t ccfg;
static bs_cal_t cal;         /* every point usable, the clean-water blank below, no noise */

/* Clean-water blank of every point. Ratios: F8/F3 = 0.06, F8/F6 = 0.02, F7/F6 = 0.05. */
#define BLANK_F3   5000
#define BLANK_F8B  300   /* F8 under blue */
#define BLANK_F6   5000
#define BLANK_F7   250
#define BLANK_F8A  100   /* F8 under amber */
#define DARK       100

static void all_points(uint8_t status)
{
    int g, d;
    for (g = 0; g < BS_NUM_GAINS; g++) {
        for (d = 0; d < BS_CAL_DUTY_STEPS; d++) {
            cal.blue[g][d].status  = status;
            cal.amber[g][d].status = status;
        }
    }
}

void setUp(void)
{
    int g, d;
    bs_detect_default_cfg(&cfg);
    bs_cal_default_cfg(&ccfg);
    memset(&cal, 0, sizeof(cal));
    cal.valid = true;
    cal.fs = FS;
    all_points(BS_CALPT_OK);
    for (g = 0; g < BS_NUM_GAINS; g++) {
        for (d = 0; d < BS_CAL_DUTY_STEPS; d++) {
            cal.blue[g][d].mean[BS_CH_F3]  = BLANK_F3;
            cal.blue[g][d].mean[BS_CH_F8]  = BLANK_F8B;
            cal.amber[g][d].mean[BS_CH_F6] = BLANK_F6;
            cal.amber[g][d].mean[BS_CH_F7] = BLANK_F7;
            cal.amber[g][d].mean[BS_CH_F8] = BLANK_F8A;
        }
    }
}

void tearDown(void) {}

/* A sample that reflects refl_pct % of the clean-water light (reflection scales the leak into
   F7 / F8 too) plus fluorescence: extra F8 under blue, extra F8 and F7 under amber. */
static void make(bs_measurement_t *m, int refl_pct, int f8_blue, int f8_amber, int f7_amber)
{
    int p, i;
    memset(m, 0, sizeof(*m));
    m->kind       = BS_SEQ_SAMPLE;
    m->attempt    = 1;
    m->gain_index = GAIN;
    m->duty_blue  = DUTY;
    m->duty_amber = DUTY;
    m->fs         = FS;
    for (p = 0; p < BS_NUM_PHASES; p++) {
        for (i = 0; i < BS_NUM_CH; i++) m->raw[p][i] = DARK;
    }
    m->raw[BS_PHASE_BLUE][BS_CH_F3]  = (uint16_t)(DARK + BLANK_F3 * refl_pct / 100);
    m->raw[BS_PHASE_BLUE][BS_CH_F8]  = (uint16_t)(DARK + BLANK_F8B * refl_pct / 100 + f8_blue);
    m->raw[BS_PHASE_AMBER][BS_CH_F6] = (uint16_t)(DARK + BLANK_F6 * refl_pct / 100);
    m->raw[BS_PHASE_AMBER][BS_CH_F7] = (uint16_t)(DARK + BLANK_F7 * refl_pct / 100 + f7_amber);
    m->raw[BS_PHASE_AMBER][BS_CH_F8] = (uint16_t)(DARK + BLANK_F8A * refl_pct / 100 + f8_amber);
    bs_compute_diffs(m, &cal);
}

static bs_det_state_t decide(int refl_pct, int f8_blue, int f8_amber, int f7_amber,
                             bs_detection_t *d)
{
    bs_measurement_t m;
    make(&m, refl_pct, f8_blue, f8_amber, f7_amber);
    bs_detect(&m, &cfg, &cal, d);
    return d->state;
}

/* ------------------------------------------------------------------ ratio maths */

static void test_diffs_are_lit_minus_dark_and_signed(void)
{
    bs_measurement_t m;
    memset(&m, 0, sizeof(m));
    m.raw[BS_PHASE_DARK1][BS_CH_F3] = 300;
    m.raw[BS_PHASE_BLUE][BS_CH_F3]  = 5000;
    m.raw[BS_PHASE_DARK2][BS_CH_F6] = 400;
    m.raw[BS_PHASE_AMBER][BS_CH_F6] = 350;
    bs_compute_diffs(&m, NULL);
    TEST_ASSERT_EQUAL_INT32(4700, m.diff_blue[BS_CH_F3]);
    TEST_ASSERT_EQUAL_INT32(-50, m.diff_amber[BS_CH_F6]);
    TEST_ASSERT_FALSE(m.has_net);
}

static void test_ratio_rise(void)
{
    TEST_ASSERT_EQUAL_INT32(10, bs_ratio_rise_pct(330, 5000, 300, 5000));
    TEST_ASSERT_EQUAL_INT32(0, bs_ratio_rise_pct(600, 10000, 300, 5000));  /* same ratio, 2x light */
    TEST_ASSERT_EQUAL_INT32(0, bs_ratio_rise_pct(150, 2500, 300, 5000));   /* same ratio, half */
    TEST_ASSERT_EQUAL_INT32(-100, bs_ratio_rise_pct(0, 5000, 300, 5000));
    TEST_ASSERT_EQUAL_INT32(400, bs_ratio_rise_pct(5, 5000, 0, 5000));     /* blank 0 counts as 1 */
    TEST_ASSERT_EQUAL_INT32(BS_RISE_CAP_PCT, bs_ratio_rise_pct(30000, 1, 1, 30000));
}

static void test_ratio_threshold(void)
{
    /* noise = 5 x 100 x (1/300 + 1/5000) = 1.8: the base wins */
    TEST_ASSERT_EQUAL_INT32(40, bs_ratio_threshold_pct(300, 0, 5000, 0, 40, 5));
    /* 10 counts: 5 x 100 x (1/10 + 1/5000) = 50.1 -> 51 */
    TEST_ASSERT_EQUAL_INT32(51, bs_ratio_threshold_pct(10, 0, 5000, 0, 50, 5));
    /* sd 20 on 100 counts: 5 x 100 x (20/100 + 1/5000) = 100.1 -> 101 */
    TEST_ASSERT_EQUAL_INT32(101, bs_ratio_threshold_pct(100, 20, 5000, 0, 50, 5));
}

/* ------------------------------------------------------------------ detection */

static void test_clear(void)
{
    bs_detection_t d;
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, decide(100, 0, 0, 0, &d));
    TEST_ASSERT_EQUAL_INT32(0, d.chl_blue);
    TEST_ASSERT_EQUAL_INT32(0, d.chl_amber);
    TEST_ASSERT_EQUAL_INT32(0, d.pc_amber);
    TEST_ASSERT_EQUAL_INT32(100, d.chl_amber_min);
    TEST_ASSERT_EQUAL_INT32(40, d.chl_blue_min);
    TEST_ASSERT_EQUAL_INT32(100, d.refl_blue);
    TEST_ASSERT_EQUAL_INT32(0, d.move_blue);
    TEST_ASSERT_TRUE(d.used_cal);
}

/* The bench problem: more or less reflection (other fill, shiny or absorbing sample) is not
   a signal. */
static void test_reflection_change_alone_is_clear(void)
{
    bs_detection_t d;
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, decide(140, 0, 0, 0, &d));
    TEST_ASSERT_EQUAL_INT32(140, d.refl_blue);
    TEST_ASSERT_EQUAL_INT32(0, d.chl_blue);
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, decide(60, 0, 0, 0, &d));
    TEST_ASSERT_EQUAL_INT32(60, d.refl_amber);
    TEST_ASSERT_EQUAL_INT32(0, d.pc_amber);
}

static void test_cyano_from_chl_amber_alone(void)
{
    bs_detection_t d;
    TEST_ASSERT_EQUAL(BS_DET_CYANO, decide(100, 0, 200, 0, &d));   /* no phycocyanin band */
    TEST_ASSERT_EQUAL_INT32(200, d.chl_amber);
    TEST_ASSERT_EQUAL(BS_DET_CYANO, decide(100, 300, 200, 0, &d)); /* with green algae too */
    TEST_ASSERT_EQUAL(BS_DET_CYANO, decide(100, 0, 200, 150, &d));
    TEST_ASSERT_EQUAL_INT32(60, d.pc_amber);                       /* reported */
    /* a sample that also absorbs light (like phycocyanin does) is still found */
    TEST_ASSERT_EQUAL(BS_DET_CYANO, decide(70, 0, 200, 150, &d));
    TEST_ASSERT_TRUE(d.chl_amber > 200);
}

static void test_other_algae_are_not_cyano(void)
{
    bs_detection_t d;
    TEST_ASSERT_EQUAL(BS_DET_ALGAE, decide(100, 300, 0, 0, &d));  /* blue: +100 % */
    TEST_ASSERT_EQUAL_INT32(100, d.chl_blue);
    /* chlorella-like: strong under blue, some chl_amber (+60 %) */
    TEST_ASSERT_EQUAL(BS_DET_ALGAE, decide(100, 300, 60, 0, &d));
    /* chlorophyll under amber only, below the cyano threshold: no answer about algae needed */
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, decide(100, 0, 60, 0, &d));
}

static void test_pc_band_alone_is_not_cyano(void)
{
    bs_detection_t d;
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, decide(100, 0, 0, 200, &d));
    TEST_ASSERT_EQUAL_INT32(80, d.pc_amber);
}

static void test_low_reflection_is_uncertain(void)
{
    bs_detection_t d;
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, decide(20, 0, 200, 150, &d));
    TEST_ASSERT_EQUAL(BS_REASON_LOW_REFLECTION, d.reason);
    TEST_ASSERT_EQUAL_INT32(20, d.refl_blue);
    TEST_ASSERT_FALSE(bs_needs_confirm(&d)); /* other light levels do not change that */
}

static void test_moving_water_is_uncertain(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    make(&m, 100, 0, 200, 0);
    m.spread_amber[BS_CH_F6] = 1000;  /* F6 changed by 20 % during the amber phase */
    bs_detect(&m, &cfg, &cal, &d);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, d.state);
    TEST_ASSERT_EQUAL(BS_REASON_MOVING, d.reason);
    TEST_ASSERT_EQUAL_INT32(20, d.move_amber);
    TEST_ASSERT_TRUE(bs_needs_confirm(&d)); /* the water may be still in the next runs */
    TEST_ASSERT_EQUAL(BS_VOTE_INVALID, bs_vote_of(&d));

    m.spread_amber[BS_CH_F6] = 400;   /* 8 %: a still sample can do that */
    m.spread_blue[BS_CH_F3]  = 4;     /* tiny counts never count as moving */
    bs_detect(&m, &cfg, &cal, &d);
    TEST_ASSERT_EQUAL(BS_DET_CYANO, d.state);
}

static void test_saturation_is_uncertain(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    make(&m, 100, 0, 200, 150);
    m.sat = true;
    bs_detect(&m, &cfg, &cal, &d);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, d.state);
    TEST_ASSERT_EQUAL(BS_REASON_SATURATED, d.reason);
}

static void test_near_threshold_only_for_cyano(void)
{
    bs_detection_t d;
    /* chl_amber +105 %, threshold 100: too close to call */
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, decide(100, 0, 105, 0, &d));
    TEST_ASSERT_EQUAL_INT32(105, d.chl_amber);
    TEST_ASSERT_EQUAL(BS_REASON_NEAR_THRESHOLD, d.reason);
    /* chl_blue +41 %, threshold 40: only information about other algae, no "near" */
    TEST_ASSERT_EQUAL(BS_DET_ALGAE, decide(100, 123, 0, 0, &d));
    TEST_ASSERT_EQUAL_INT32(41, d.chl_blue);
}

static void test_not_calibrated(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    cal.valid = false;
    make(&m, 100, 0, 200, 150);
    bs_detect(&m, &cfg, &cal, &d);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, d.state);
    TEST_ASSERT_EQUAL(BS_REASON_NOT_CALIBRATED, d.reason);
    TEST_ASSERT_FALSE(d.used_cal);
    TEST_ASSERT_EQUAL_INT32(0, d.chl_amber);

    bs_detect(&m, &cfg, NULL, &d);
    TEST_ASSERT_EQUAL(BS_REASON_NOT_CALIBRATED, d.reason);
}

static void test_no_cal_point(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    cal.amber[GAIN][DUTY_STEP].status = BS_CALPT_SATURATED;
    make(&m, 100, 0, 200, 150);
    TEST_ASSERT_FALSE(m.has_net);
    bs_detect(&m, &cfg, &cal, &d);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, d.state);
    TEST_ASSERT_EQUAL(BS_REASON_NO_CAL_POINT, d.reason);
}

static void test_noisy_point_raises_its_threshold(void)
{
    bs_detection_t d;
    cal.amber[GAIN][DUTY_STEP].sd[BS_CH_F8] = 40; /* F8 under amber: 100 +/- 40 in clean water */
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, decide(100, 0, 150, 0, &d));
    TEST_ASSERT_EQUAL_INT32(201, d.chl_amber_min);  /* 5 x 100 x (40/100 + 1/5000) = 200.1 */
    TEST_ASSERT_EQUAL_INT32(150, d.chl_amber);      /* within that noise */
}

static void test_cal_measurement_has_no_net(void)
{
    bs_measurement_t m;
    make(&m, 100, 0, 200, 150);
    m.kind = BS_SEQ_CAL;
    bs_compute_diffs(&m, &cal);
    TEST_ASSERT_FALSE(m.has_net);
}

/* ------------------------------------------------------------------ real bench data */

/* Numbers copied from gui/logs/log_261125_232725.txt (25 Nov 2026), gain 128x. "old" is the
   calibration stored before that session (another fill / setup), "new" the one made on the
   clean water of that session. With the count-based rule the aluminium sheet and the dry
   powder came out "cyano", the old-fill water "amber only" and spirulina "inconsistent". */
#define G64  7
#define G128 8

static void real_point_g(bs_cal_t *c, bs_led_t led, uint8_t gain, uint8_t duty,
                         const int16_t blank[BS_NUM_CH], const uint16_t sd[BS_NUM_CH])
{
    bs_cal_point_t *p = (led == BS_LED_BLUE) ? &c->blue[gain][duty / 10 - 1]
                                             : &c->amber[gain][duty / 10 - 1];
    p->status = BS_CALPT_OK;
    memcpy(p->mean, blank, sizeof(p->mean));
    memcpy(p->sd, sd, sizeof(p->sd));
}

static void real_point(bs_cal_t *c, bs_led_t led, uint8_t duty, const int16_t blank[BS_NUM_CH],
                       const uint16_t sd[BS_NUM_CH])
{
    real_point_g(c, led, G128, duty, blank, sd);
}

/* spread_f3 / spread_f6: how much F3 / F6 changed within the phase (at least |rise| of the log). */
static bs_det_state_t real_test_g(const bs_cal_t *c, uint8_t gain, uint8_t duty,
                                  const uint16_t diff_b[BS_NUM_CH], const uint16_t diff_a[BS_NUM_CH],
                                  int32_t spread_f3, int32_t spread_f6, bs_detection_t *d)
{
    bs_measurement_t m;
    memset(&m, 0, sizeof(m));
    m.kind = BS_SEQ_SAMPLE;
    m.attempt = 1;
    m.gain_index = gain;
    m.duty_blue = m.duty_amber = duty;
    m.fs = FS;
    memcpy(m.raw[BS_PHASE_BLUE], diff_b, sizeof(m.raw[0]));   /* dark phases were 0 */
    memcpy(m.raw[BS_PHASE_AMBER], diff_a, sizeof(m.raw[0]));
    m.spread_blue[BS_CH_F3]  = spread_f3;
    m.spread_amber[BS_CH_F6] = spread_f6;
    bs_compute_diffs(&m, c);
    bs_detect(&m, &cfg, c, d);
    return d->state;
}

static bs_det_state_t real_test(const bs_cal_t *c, uint8_t duty, const uint16_t diff_b[BS_NUM_CH],
                                const uint16_t diff_a[BS_NUM_CH], bs_detection_t *d)
{
    return real_test_g(c, G128, duty, diff_b, diff_a, 0, 0, d);
}

static void test_bench_log_25_nov_2026(void)
{
    static const int16_t old_b50[BS_NUM_CH]  = {41, 828, 788, 71, 33, 28, 46, 50, 1197, 22};
    static const int16_t old_a50[BS_NUM_CH]  = {23, 20, 48, 22, 672, 1443, 63, 26, 737, 54};
    static const int16_t old_b100[BS_NUM_CH] = {82, 1629, 1564, 142, 65, 56, 92, 99, 2364, 45};
    static const int16_t old_a100[BS_NUM_CH] = {45, 38, 94, 43, 1290, 2808, 125, 51, 1426, 105};
    static const int16_t new_b100[BS_NUM_CH] = {76, 1581, 1688, 144, 65, 53, 88, 101, 2177, 43};
    static const int16_t new_a100[BS_NUM_CH] = {47, 41, 99, 43, 1293, 3022, 164, 55, 1332, 100};
    static const uint16_t sd0[BS_NUM_CH] = {0};
    static const uint16_t new_sd_b[BS_NUM_CH] = {0, 2, 5, 0, 0, 0, 0, 0, 1, 0};
    static const uint16_t new_sd_a[BS_NUM_CH] = {0, 0, 0, 0, 3, 8, 0, 0, 3, 0};

    static const uint16_t water_a_b[BS_NUM_CH] = {68, 1369, 1499, 131, 58, 47, 79, 89, 2007, 40};
    static const uint16_t water_a_a[BS_NUM_CH] = {41, 35, 84, 38, 1098, 2563, 147, 46, 1204, 90};
    static const uint16_t alu_b[BS_NUM_CH] = {138, 4280, 2529, 171, 101, 94, 147, 201, 4134, 48};
    static const uint16_t alu_a[BS_NUM_CH] = {107, 88, 214, 110, 3250, 6039, 167, 108, 3358, 256};
    static const uint16_t dry_b[BS_NUM_CH] = {120, 3121, 2528, 199, 97, 86, 142, 176, 3257, 59};
    static const uint16_t dry_a[BS_NUM_CH] = {78, 66, 163, 70, 2157, 4750, 181, 94, 1987, 157};
    static const uint16_t water_d_b[BS_NUM_CH] = {77, 1594, 1694, 145, 66, 54, 89, 102, 2194, 43};
    static const uint16_t water_d_a[BS_NUM_CH] = {47, 42, 100, 44, 1312, 3055, 164, 56, 1350, 102};
    static const uint16_t sp_hi_b[BS_NUM_CH] = {75, 1550, 1804, 156, 70, 57, 102, 126, 2240, 47};
    static const uint16_t sp_hi_a[BS_NUM_CH] = {48, 46, 91, 44, 1051, 2570, 377, 332, 1299, 105};
    static const uint16_t sp_lo_b[BS_NUM_CH] = {57, 1403, 1514, 123, 57, 44, 81, 96, 2010, 39};
    static const uint16_t sp_lo_a[BS_NUM_CH] = {40, 36, 82, 37, 1049, 2443, 212, 121, 1195, 90};

    static bs_cal_t old_cal, new_cal;
    bs_detection_t d;

    memset(&old_cal, 0, sizeof(old_cal));
    old_cal.valid = true;
    old_cal.fs = FS;
    real_point(&old_cal, BS_LED_BLUE, 50, old_b50, sd0);
    real_point(&old_cal, BS_LED_AMBER, 50, old_a50, sd0);
    real_point(&old_cal, BS_LED_BLUE, 100, old_b100, sd0);
    real_point(&old_cal, BS_LED_AMBER, 100, old_a100, sd0);
    new_cal = old_cal;
    real_point(&new_cal, BS_LED_BLUE, 100, new_b100, new_sd_b);
    real_point(&new_cal, BS_LED_AMBER, 100, new_a100, new_sd_a);

    /* not fluorescent: clear, whatever the reflection did */
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, real_test(&old_cal, 100, water_a_b, water_a_a, &d));
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, real_test(&old_cal, 50, alu_b, alu_a, &d));
    TEST_ASSERT_TRUE(d.refl_blue > 300);   /* the sheet reflected 3x the light of water */
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, real_test(&old_cal, 100, dry_b, dry_a, &d));
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, real_test(&new_cal, 100, water_d_b, water_d_a, &d));

    /* spirulina in water: cyanobacteria, from chl_amber */
    TEST_ASSERT_EQUAL(BS_DET_CYANO, real_test(&new_cal, 100, sp_hi_b, sp_hi_a, &d));
    TEST_ASSERT_TRUE(d.chl_amber > 500);
    TEST_ASSERT_TRUE(d.chl_blue < d.chl_blue_min); /* blue barely excites cyanobacteria */
    TEST_ASSERT_EQUAL(BS_DET_CYANO, real_test(&new_cal, 100, sp_lo_b, sp_lo_a, &d));
    TEST_ASSERT_TRUE(d.chl_amber > 150);
    TEST_ASSERT_TRUE(d.refl_amber < 90);           /* it also absorbs amber */
}

/* gui/logs/log_261126_133419.txt, log_261126_220820.txt and log_261126_233237.txt, all with the
   calibration made at 13:35 on 26 Nov. With the protocol 5 rule (cyano needed pc_amber too) the
   dense spirulina was "near threshold" and the spirulina + chlorella mix "algae". */
static void test_bench_logs_26_nov_2026(void)
{
    static const int16_t b64[BS_NUM_CH]  = {39, 848, 983, 81, 36, 28, 48, 56, 1192, 24};
    static const int16_t a64[BS_NUM_CH]  = {23, 20, 46, 21, 596, 1454, 93, 27, 609, 47};
    static const int16_t b128[BS_NUM_CH] = {77, 1684, 1948, 161, 72, 57, 94, 112, 2349, 48};
    static const int16_t a128[BS_NUM_CH] = {45, 40, 91, 42, 1183, 2896, 184, 53, 1197, 92};
    static const uint16_t sd_b64[BS_NUM_CH]  = {0, 1, 1, 0, 0, 0, 0, 0, 1, 0};
    static const uint16_t sd_a64[BS_NUM_CH]  = {0, 0, 0, 0, 1, 1, 0, 0, 1, 0};
    static const uint16_t sd_b128[BS_NUM_CH] = {0, 2, 2, 0, 0, 0, 0, 0, 2, 0};
    static const uint16_t sd_a128[BS_NUM_CH] = {0, 0, 0, 0, 1, 2, 0, 0, 1, 0};

    /* 128x, 100 % */
    static const uint16_t clean_b[BS_NUM_CH] = {69, 1591, 1600, 127, 60, 49, 83, 99, 2085, 35};
    static const uint16_t clean_a[BS_NUM_CH] = {43, 38, 90, 41, 1211, 2731, 147, 50, 1284, 96};
    static const uint16_t chlo_b[BS_NUM_CH]  = {51, 1240, 1276, 109, 52, 40, 78, 133, 1871, 38};
    static const uint16_t chlo_a[BS_NUM_CH]  = {38, 33, 77, 36, 1000, 2331, 145, 62, 1116, 86};
    static const uint16_t dense_b[BS_NUM_CH] = {47, 1299, 1337, 103, 49, 38, 72, 92, 1773, 33};
    static const uint16_t dense_a[BS_NUM_CH] = {45, 40, 87, 44, 1127, 2544, 229, 180, 1327, 105};
    static const uint16_t mixh_b[BS_NUM_CH]  = {63, 1321, 1378, 119, 55, 45, 82, 125, 1892, 41};
    static const uint16_t mixh_a[BS_NUM_CH]  = {41, 38, 81, 39, 1020, 2304, 195, 143, 1186, 98};
    static const uint16_t mixl_b[BS_NUM_CH]  = {55, 1127, 1181, 100, 46, 39, 66, 87, 1589, 31};
    static const uint16_t mixl_a[BS_NUM_CH]  = {35, 31, 70, 34, 902, 2038, 189, 121, 1082, 82};
    static const uint16_t shake_b[BS_NUM_CH] = {51, 811, 908, 94, 29, 24, 40, 30, 1019, 24};
    static const uint16_t shake_a[BS_NUM_CH] = {36, 23, 52, 45, 734, 2813, 455, 46, 1102, 89};
    /* 64x, 100 % */
    static const uint16_t trace_b[BS_NUM_CH] = {24, 588, 673, 55, 26, 19, 38, 51, 949, 18};
    static const uint16_t trace_a[BS_NUM_CH] = {16, 14, 32, 15, 401, 991, 70, 22, 404, 31};
    static const uint16_t milk_b[BS_NUM_CH]  = {103, 3563, 2871, 173, 101, 84, 132, 195, 3586, 50};
    static const uint16_t milk_a[BS_NUM_CH]  = {60, 50, 120, 56, 1643, 3634, 164, 68, 1867, 143};

    static bs_cal_t c;
    bs_detection_t d;

    memset(&c, 0, sizeof(c));
    c.valid = true;
    c.fs = FS;
    real_point_g(&c, BS_LED_BLUE, G64, 100, b64, sd_b64);
    real_point_g(&c, BS_LED_AMBER, G64, 100, a64, sd_a64);
    real_point_g(&c, BS_LED_BLUE, G128, 100, b128, sd_b128);
    real_point_g(&c, BS_LED_AMBER, G128, 100, a128, sd_a128);

    /* no cyanobacteria */
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, real_test_g(&c, G128, 100, clean_b, clean_a, 8, 16, &d));
    TEST_ASSERT_EQUAL(BS_DET_ALGAE, real_test_g(&c, G128, 100, chlo_b, chlo_a, 9, 36, &d));
    TEST_ASSERT_TRUE(d.chl_amber > 30 && d.chl_amber < 60);   /* amber excites chlorella a bit */
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, real_test_g(&c, G64, 100, trace_b, trace_a, 1, 18, &d));
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, real_test_g(&c, G64, 100, milk_b, milk_a, 10, 18, &d));
    TEST_ASSERT_TRUE(d.refl_blue > 250);                      /* milky water: 3x the light */

    /* cyanobacteria: dense spirulina and the spirulina + chlorella mixes */
    TEST_ASSERT_EQUAL(BS_DET_CYANO, real_test_g(&c, G128, 100, dense_b, dense_a, 6, 51, &d));
    TEST_ASSERT_TRUE(d.pc_amber < 50);                        /* the band that held it back */
    TEST_ASSERT_EQUAL(BS_DET_CYANO, real_test_g(&c, G128, 100, mixh_b, mixh_a, 3, 10, &d));
    TEST_ASSERT_TRUE(d.chl_blue > d.chl_blue_min);            /* the chlorella shows too */
    TEST_ASSERT_EQUAL(BS_DET_CYANO, real_test_g(&c, G128, 100, mixl_b, mixl_a, 1, 12, &d));

    /* shaken clean water: F3 changed by 294 counts within the blue phase */
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, real_test_g(&c, G128, 100, shake_b, shake_a, 294, 406, &d));
    TEST_ASSERT_EQUAL(BS_REASON_MOVING, d.reason);
    TEST_ASSERT_TRUE(d.chl_amber < 50);                       /* never looks like cyanobacteria */
}

/* ------------------------------------------------------------------ one grid point */

static void add_run(bs_cal_acc_t *acc, int f3, int f8, bool sat, uint16_t dark_clear)
{
    int32_t diff[BS_NUM_CH];
    memset(diff, 0, sizeof(diff));
    diff[BS_CH_F3] = f3;
    diff[BS_CH_F8] = f8;
    bs_cal_add(acc, diff, sat, dark_clear);
}

static void test_point_mean_and_sd(void)
{
    bs_cal_acc_t acc;
    bs_cal_point_t pt;
    bs_cal_begin(&acc);
    /* F8: 1000 +/- 20 */
    add_run(&acc, 4000, 980, false, 0);
    add_run(&acc, 4000, 1020, false, 0);
    add_run(&acc, 4000, 980, false, 0);
    add_run(&acc, 4000, 1020, false, 0);
    TEST_ASSERT_EQUAL(BS_CALPT_OK, bs_cal_finish_point(&acc, &ccfg, FS, BS_LED_BLUE, &pt));
    TEST_ASSERT_EQUAL_UINT8(BS_CALPT_OK, pt.status);
    TEST_ASSERT_EQUAL_INT16(1000, pt.mean[BS_CH_F8]);
    TEST_ASSERT_EQUAL_UINT16(23, pt.sd[BS_CH_F8]); /* sample sd: sqrt(1600 * 4 / 3) = 23.09 */
    TEST_ASSERT_EQUAL_UINT16(0, pt.sd[BS_CH_F3]);
}

static void test_point_statuses(void)
{
    bs_cal_acc_t acc;
    bs_cal_point_t pt;

    bs_cal_begin(&acc);
    add_run(&acc, 4000, 100, true, 0);
    TEST_ASSERT_EQUAL(BS_CALPT_SATURATED, bs_cal_finish_point(&acc, &ccfg, FS, BS_LED_BLUE, &pt));

    bs_cal_begin(&acc);
    add_run(&acc, 4000, 100, false, 10000); /* dark Clear above half of fs */
    TEST_ASSERT_EQUAL(BS_CALPT_AMBIENT, bs_cal_finish_point(&acc, &ccfg, FS, BS_LED_BLUE, &pt));

    bs_cal_begin(&acc);
    add_run(&acc, 20, 100, false, 0);        /* F3 hardly lit */
    TEST_ASSERT_EQUAL(BS_CALPT_WEAK, bs_cal_finish_point(&acc, &ccfg, FS, BS_LED_BLUE, &pt));

    bs_cal_begin(&acc);
    add_run(&acc, 4000, 1000, false, 0);
    add_run(&acc, 4000, 2000, false, 0);     /* F8 sd 707: above 50 and 10 % of 1500 */
    TEST_ASSERT_EQUAL(BS_CALPT_UNSTABLE, bs_cal_finish_point(&acc, &ccfg, FS, BS_LED_BLUE, &pt));

    bs_cal_begin(&acc);
    TEST_ASSERT_EQUAL(BS_CALPT_NONE, bs_cal_finish_point(&acc, &ccfg, FS, BS_LED_BLUE, &pt));
}

static void test_amber_point_checks_f6_and_f8(void)
{
    bs_cal_acc_t acc;
    bs_cal_point_t pt;
    int32_t diff[BS_NUM_CH];
    memset(diff, 0, sizeof(diff));
    diff[BS_CH_F3] = 4000; /* blue channel lit, amber channel F6 not: weak for amber */
    bs_cal_begin(&acc);
    bs_cal_add(&acc, diff, false, 0);
    TEST_ASSERT_EQUAL(BS_CALPT_WEAK, bs_cal_finish_point(&acc, &ccfg, FS, BS_LED_AMBER, &pt));

    /* amber: F6 lit, F7 steady, F8 (the chl_amber numerator) noisy: unstable */
    bs_cal_begin(&acc);
    memset(diff, 0, sizeof(diff));
    diff[BS_CH_F6] = 4000;
    diff[BS_CH_F7] = 200;
    diff[BS_CH_F8] = 100;
    bs_cal_add(&acc, diff, false, 0);
    diff[BS_CH_F8] = 300;
    bs_cal_add(&acc, diff, false, 0);
    TEST_ASSERT_EQUAL(BS_CALPT_UNSTABLE, bs_cal_finish_point(&acc, &ccfg, FS, BS_LED_AMBER, &pt));
}

/* ------------------------------------------------------------------ grid */

static void test_lookup_exact_and_interpolated(void)
{
    int32_t mean[BS_NUM_CH], sd[BS_NUM_CH];
    cal.blue[GAIN][4].mean[BS_CH_F8] = 500;  /* 50 % */
    cal.blue[GAIN][4].sd[BS_CH_F8]   = 10;
    cal.blue[GAIN][5].mean[BS_CH_F8] = 600;  /* 60 % */
    cal.blue[GAIN][5].sd[BS_CH_F8]   = 14;

    TEST_ASSERT_TRUE(bs_cal_lookup(&cal, BS_LED_BLUE, GAIN, 50, FS, mean, sd));
    TEST_ASSERT_EQUAL_INT32(500, mean[BS_CH_F8]);
    TEST_ASSERT_EQUAL_INT32(10, sd[BS_CH_F8]);

    TEST_ASSERT_TRUE(bs_cal_lookup(&cal, BS_LED_BLUE, GAIN, 53, FS, mean, sd));
    TEST_ASSERT_EQUAL_INT32(530, mean[BS_CH_F8]); /* linear */
    TEST_ASSERT_EQUAL_INT32(14, sd[BS_CH_F8]);    /* the larger noise */
}

static void test_lookup_refuses(void)
{
    int32_t mean[BS_NUM_CH], sd[BS_NUM_CH];
    TEST_ASSERT_FALSE(bs_cal_lookup(&cal, BS_LED_BLUE, GAIN, 5, FS, mean, sd));    /* < 10 % */
    TEST_ASSERT_FALSE(bs_cal_lookup(&cal, BS_LED_BLUE, GAIN, 50, 9000, mean, sd)); /* other fs */
    TEST_ASSERT_FALSE(bs_cal_lookup(&cal, BS_LED_BLUE, 11, 50, FS, mean, sd));     /* bad gain */
    cal.blue[GAIN][5].status = BS_CALPT_SATURATED;
    TEST_ASSERT_TRUE(bs_cal_lookup(&cal, BS_LED_BLUE, GAIN, 50, FS, mean, sd));
    TEST_ASSERT_FALSE(bs_cal_lookup(&cal, BS_LED_BLUE, GAIN, 55, FS, mean, sd));   /* needs 60 % */
    TEST_ASSERT_FALSE(bs_cal_lookup(&cal, BS_LED_BLUE, GAIN, 60, FS, mean, sd));
    TEST_ASSERT_TRUE(bs_cal_lookup(&cal, BS_LED_AMBER, GAIN, 60, FS, mean, sd));   /* amber is separate */
    cal.valid = false;
    TEST_ASSERT_FALSE(bs_cal_lookup(&cal, BS_LED_BLUE, GAIN, 50, FS, mean, sd));
}

static void test_matches_needs_both_leds(void)
{
    TEST_ASSERT_TRUE(bs_cal_matches(&cal, GAIN, 50, 70, FS));
    cal.amber[GAIN][6].status = BS_CALPT_WEAK; /* 70 % */
    TEST_ASSERT_FALSE(bs_cal_matches(&cal, GAIN, 50, 70, FS));
    TEST_ASSERT_FALSE(bs_cal_matches(NULL, GAIN, 50, 50, FS));
}

static void test_summary(void)
{
    bs_cal_result_t r;
    bs_cal_summarize(&cal, &r);
    TEST_ASSERT_TRUE(r.ok);
    TEST_ASSERT_EQUAL_UINT8(BS_CAL_STEPS, r.usable_blue);

    all_points(BS_CALPT_WEAK);
    cal.blue[0][0].status = BS_CALPT_SATURATED;
    bs_cal_summarize(&cal, &r);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL(BS_CAL_LED_NOT_SEEN, r.reason);

    cal.amber[3][3].status = BS_CALPT_AMBIENT; /* light leaks are named first */
    bs_cal_summarize(&cal, &r);
    TEST_ASSERT_EQUAL(BS_CAL_AMBIENT_LIGHT, r.reason);

    all_points(BS_CALPT_WEAK);
    cal.blue[2][2].status = BS_CALPT_OK;       /* one LED only: still not usable */
    bs_cal_summarize(&cal, &r);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_UINT8(1, r.usable_blue);
}

/* ------------------------------------------------------------------ confirmation */

static bs_det_state_t verdict(int clear, int algae, int cyano, int near, int invalid,
                              bs_det_reason_t *reason)
{
    uint8_t v[BS_NUM_VOTES] = {0};
    bs_det_state_t st;
    v[BS_VOTE_CLEAR] = (uint8_t)clear;
    v[BS_VOTE_ALGAE] = (uint8_t)algae;
    v[BS_VOTE_CYANO] = (uint8_t)cyano;
    v[BS_VOTE_NEAR] = (uint8_t)near;
    v[BS_VOTE_INVALID] = (uint8_t)invalid;
    bs_confirm_verdict(v, &cfg, &st, reason);
    return st;
}

static void test_verdict(void)
{
    bs_det_reason_t r;
    TEST_ASSERT_EQUAL(BS_DET_CYANO, verdict(0, 2, 11, 0, 0, &r));
    TEST_ASSERT_EQUAL(BS_DET_ALGAE, verdict(1, 9, 0, 0, 3, &r)); /* 10 of 10 answers: no cyano */
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, verdict(12, 0, 0, 0, 1, &r));
    /* clear and algae both mean "no cyanobacteria": they agree */
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, verdict(5, 4, 0, 0, 0, &r));
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, verdict(3, 4, 6, 0, 0, &r)); /* 7 of 13 < 67 % */
    TEST_ASSERT_EQUAL(BS_REASON_INCONSISTENT, r);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, verdict(0, 0, 4, 0, 9, &r)); /* 4 of 13 answered */
    TEST_ASSERT_EQUAL(BS_REASON_FEW_VALID, r);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, verdict(1, 0, 1, 9, 0, &r));
    TEST_ASSERT_EQUAL(BS_REASON_NEAR_THRESHOLD, r);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, verdict(0, 0, 0, 0, 0, &r));
    TEST_ASSERT_EQUAL(BS_REASON_FEW_VALID, r);
}

static void test_votes_and_confirm_trigger(void)
{
    bs_detection_t d;
    decide(100, 0, 0, 0, &d);
    TEST_ASSERT_EQUAL(BS_VOTE_CLEAR, bs_vote_of(&d));
    TEST_ASSERT_FALSE(bs_needs_confirm(&d));
    decide(100, 300, 0, 0, &d);
    TEST_ASSERT_EQUAL(BS_VOTE_ALGAE, bs_vote_of(&d));
    TEST_ASSERT_FALSE(bs_needs_confirm(&d)); /* no cyanobacteria signal: nothing to confirm */
    decide(100, 0, 200, 0, &d);
    TEST_ASSERT_EQUAL(BS_VOTE_CYANO, bs_vote_of(&d));
    TEST_ASSERT_TRUE(bs_needs_confirm(&d));
    decide(100, 0, 105, 0, &d); /* near the chl_amber threshold */
    TEST_ASSERT_EQUAL(BS_VOTE_NEAR, bs_vote_of(&d));
    TEST_ASSERT_TRUE(bs_needs_confirm(&d));
    decide(20, 0, 0, 0, &d);    /* low reflection: no answer */
    TEST_ASSERT_EQUAL(BS_VOTE_INVALID, bs_vote_of(&d));
    cal.valid = false;
    decide(100, 0, 200, 150, &d);
    TEST_ASSERT_EQUAL(BS_VOTE_INVALID, bs_vote_of(&d));
    TEST_ASSERT_FALSE(bs_needs_confirm(&d)); /* nothing to sweep over */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_diffs_are_lit_minus_dark_and_signed);
    RUN_TEST(test_ratio_rise);
    RUN_TEST(test_ratio_threshold);
    RUN_TEST(test_clear);
    RUN_TEST(test_reflection_change_alone_is_clear);
    RUN_TEST(test_cyano_from_chl_amber_alone);
    RUN_TEST(test_other_algae_are_not_cyano);
    RUN_TEST(test_pc_band_alone_is_not_cyano);
    RUN_TEST(test_low_reflection_is_uncertain);
    RUN_TEST(test_moving_water_is_uncertain);
    RUN_TEST(test_saturation_is_uncertain);
    RUN_TEST(test_near_threshold_only_for_cyano);
    RUN_TEST(test_not_calibrated);
    RUN_TEST(test_no_cal_point);
    RUN_TEST(test_noisy_point_raises_its_threshold);
    RUN_TEST(test_bench_log_25_nov_2026);
    RUN_TEST(test_bench_logs_26_nov_2026);
    RUN_TEST(test_cal_measurement_has_no_net);
    RUN_TEST(test_point_mean_and_sd);
    RUN_TEST(test_point_statuses);
    RUN_TEST(test_amber_point_checks_f6_and_f8);
    RUN_TEST(test_lookup_exact_and_interpolated);
    RUN_TEST(test_lookup_refuses);
    RUN_TEST(test_matches_needs_both_leds);
    RUN_TEST(test_summary);
    RUN_TEST(test_verdict);
    RUN_TEST(test_votes_and_confirm_trigger);
    return UNITY_END();
}
