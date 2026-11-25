/* Unit tests for lib/bacteria_sensor/bs_detect.c and bs_cal.c. Run: pio test -e native -f test_detect */
#include <string.h>
#include <unity.h>

#include "bs_cal.h"
#include "bs_detect.h"

#define FS 18000
#define GAIN 7          /* 64x */
#define DUTY 50
#define DUTY_STEP 4     /* 50 % */

static bs_detect_cfg_t cfg;  /* min_signal set to 200 below, so both thresholds are 200 */
static bs_cal_cfg_t ccfg;
static bs_cal_t cal;         /* every point usable, no leakage, no noise */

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
    bs_detect_default_cfg(&cfg);
    cfg.min_signal = 200;
    bs_cal_default_cfg(&ccfg);
    memset(&cal, 0, sizeof(cal));
    cal.valid = true;
    cal.fs = FS;
    all_points(BS_CALPT_OK);
}

void tearDown(void) {}

/* A sample measurement with these extra counts in F8 under blue and F7 under amber. */
static void make(bs_measurement_t *m, int chl, int pc)
{
    memset(m, 0, sizeof(*m));
    m->kind       = BS_SEQ_SAMPLE;
    m->attempt    = 1;
    m->gain_index = GAIN;
    m->duty_blue  = DUTY;
    m->duty_amber = DUTY;
    m->fs         = FS;
    m->raw[BS_PHASE_DARK1][BS_CH_F8] = 100;
    m->raw[BS_PHASE_BLUE][BS_CH_F8]  = (uint16_t)(100 + chl);
    m->raw[BS_PHASE_DARK2][BS_CH_F7] = 50;
    m->raw[BS_PHASE_AMBER][BS_CH_F7] = (uint16_t)(50 + pc);
    bs_compute_diffs(m, &cal);
}

static bs_det_state_t decide(int chl, int pc, bs_detection_t *d)
{
    bs_measurement_t m;
    make(&m, chl, pc);
    bs_detect(&m, &cfg, &cal, d);
    return d->state;
}

/* ------------------------------------------------------------------ detection */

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

static void test_clear(void)
{
    bs_detection_t d;
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, decide(50, 30, &d));
    TEST_ASSERT_EQUAL_INT32(50, d.chl);
    TEST_ASSERT_EQUAL_INT32(30, d.pc);
    TEST_ASSERT_EQUAL_INT32(200, d.chl_min);
    TEST_ASSERT_TRUE(d.used_cal);
}

static void test_cyano_needs_both_leds(void)
{
    bs_detection_t d;
    TEST_ASSERT_EQUAL(BS_DET_CYANO, decide(1000, 600, &d)); /* ratio 60 % */
    TEST_ASSERT_EQUAL_INT32(60, d.ratio_pct);
}

static void test_algae_blue_only(void)
{
    bs_detection_t d;
    TEST_ASSERT_EQUAL(BS_DET_ALGAE, decide(1000, 50, &d));
}

static void test_amber_only_is_uncertain_amber_only(void)
{
    bs_detection_t d;
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, decide(0, 2000, &d));
    TEST_ASSERT_EQUAL(BS_REASON_AMBER_ONLY, d.reason);
    TEST_ASSERT_EQUAL_INT32(BS_RATIO_CAP_PCT, d.ratio_pct);
}

static void test_saturation_is_uncertain(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    make(&m, 1000, 600);
    m.sat = true;
    bs_detect(&m, &cfg, &cal, &d);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, d.state);
    TEST_ASSERT_EQUAL(BS_REASON_SATURATED, d.reason);
}

static void test_near_threshold_is_uncertain(void)
{
    bs_detection_t d;
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, decide(190, 0, &d)); /* 5 % below chl_min */
    TEST_ASSERT_EQUAL(BS_REASON_NEAR_THRESHOLD, d.reason);
}

static void test_not_calibrated(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    cal.valid = false;
    make(&m, 1000, 600);
    bs_detect(&m, &cfg, &cal, &d);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, d.state);
    TEST_ASSERT_EQUAL(BS_REASON_NOT_CALIBRATED, d.reason);
    TEST_ASSERT_FALSE(d.used_cal);
    TEST_ASSERT_EQUAL_INT32(1000, d.chl); /* raw diff still reported */

    bs_detect(&m, &cfg, NULL, &d);
    TEST_ASSERT_EQUAL(BS_REASON_NOT_CALIBRATED, d.reason);
}

static void test_no_cal_point(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    cal.amber[GAIN][DUTY_STEP].status = BS_CALPT_SATURATED;
    make(&m, 1000, 600);
    TEST_ASSERT_FALSE(m.has_net);
    bs_detect(&m, &cfg, &cal, &d);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, d.state);
    TEST_ASSERT_EQUAL(BS_REASON_NO_CAL_POINT, d.reason);
}

static void test_leakage_and_thresholds_come_from_the_point(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    cal.amber[GAIN][DUTY_STEP].mean[BS_CH_F7] = 5000; /* amber reflection in clean water */
    cal.amber[GAIN][DUTY_STEP].sd[BS_CH_F7]   = 60;
    make(&m, 0, 5050);
    TEST_ASSERT_TRUE(m.has_net);
    TEST_ASSERT_EQUAL_INT32(50, m.net_amber[BS_CH_F7]);
    bs_detect(&m, &cfg, &cal, &d);
    TEST_ASSERT_EQUAL_INT32(50, d.pc);
    TEST_ASSERT_EQUAL_INT32(300, d.pc_min); /* max(200, 5 x 60, 3 % of 5000 = 150) */
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, d.state);
}

static void test_cal_measurement_has_no_net(void)
{
    bs_measurement_t m;
    make(&m, 1000, 30);
    m.kind = BS_SEQ_CAL;
    bs_compute_diffs(&m, &cal);
    TEST_ASSERT_FALSE(m.has_net);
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
    /* threshold: max(30, 5 x 23, 3 % of 1000) = 115 */
    bs_detect_default_cfg(&cfg);
    TEST_ASSERT_EQUAL_INT32(115, bs_cal_threshold(pt.mean[BS_CH_F8], pt.sd[BS_CH_F8], &cfg));
    TEST_ASSERT_EQUAL_INT32(30, bs_cal_threshold(0, 0, &cfg));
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

static void test_amber_point_checks_f6_and_f7(void)
{
    bs_cal_acc_t acc;
    bs_cal_point_t pt;
    int32_t diff[BS_NUM_CH];
    memset(diff, 0, sizeof(diff));
    diff[BS_CH_F3] = 4000; /* blue channel lit, amber channel F6 not: weak for amber */
    bs_cal_begin(&acc);
    bs_cal_add(&acc, diff, false, 0);
    TEST_ASSERT_EQUAL(BS_CALPT_WEAK, bs_cal_finish_point(&acc, &ccfg, FS, BS_LED_AMBER, &pt));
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

static bs_det_state_t verdict(int clear, int algae, int cyano, int amber, int near, int invalid,
                              bs_det_reason_t *reason)
{
    uint8_t v[BS_NUM_VOTES] = {0};
    bs_det_state_t st;
    v[BS_VOTE_CLEAR] = (uint8_t)clear;
    v[BS_VOTE_ALGAE] = (uint8_t)algae;
    v[BS_VOTE_CYANO] = (uint8_t)cyano;
    v[BS_VOTE_AMBER_ONLY] = (uint8_t)amber;
    v[BS_VOTE_NEAR] = (uint8_t)near;
    v[BS_VOTE_INVALID] = (uint8_t)invalid;
    bs_confirm_verdict(v, &cfg, &st, reason);
    return st;
}

static void test_verdict(void)
{
    bs_det_reason_t r;
    TEST_ASSERT_EQUAL(BS_DET_CYANO, verdict(0, 2, 11, 0, 0, 0, &r));
    TEST_ASSERT_EQUAL(BS_DET_ALGAE, verdict(1, 9, 0, 0, 0, 3, &r)); /* 9 of 10 answers */
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, verdict(12, 0, 0, 0, 0, 1, &r));
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, verdict(0, 0, 0, 10, 3, 0, &r));
    TEST_ASSERT_EQUAL(BS_REASON_AMBER_ONLY, r);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, verdict(0, 0, 6, 7, 0, 0, &r)); /* 7 of 13 < 67 % */
    TEST_ASSERT_EQUAL(BS_REASON_INCONSISTENT, r);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, verdict(0, 0, 4, 0, 0, 9, &r)); /* 4 of 13 answered */
    TEST_ASSERT_EQUAL(BS_REASON_FEW_VALID, r);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, verdict(1, 0, 1, 0, 9, 0, &r));
    TEST_ASSERT_EQUAL(BS_REASON_NEAR_THRESHOLD, r);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, verdict(0, 0, 0, 0, 0, 0, &r));
    TEST_ASSERT_EQUAL(BS_REASON_FEW_VALID, r);
}

static void test_votes_and_confirm_trigger(void)
{
    bs_detection_t d;
    decide(0, 0, &d);
    TEST_ASSERT_EQUAL(BS_VOTE_CLEAR, bs_vote_of(&d));
    TEST_ASSERT_FALSE(bs_needs_confirm(&d));
    decide(0, 1000, &d);
    TEST_ASSERT_EQUAL(BS_VOTE_AMBER_ONLY, bs_vote_of(&d));
    TEST_ASSERT_TRUE(bs_needs_confirm(&d));
    decide(1000, 900, &d);
    TEST_ASSERT_EQUAL(BS_VOTE_CYANO, bs_vote_of(&d));
    TEST_ASSERT_TRUE(bs_needs_confirm(&d));
    decide(205, 0, &d); /* near the 200 threshold */
    TEST_ASSERT_EQUAL(BS_VOTE_NEAR, bs_vote_of(&d));
    cal.valid = false;
    decide(1000, 900, &d);
    TEST_ASSERT_EQUAL(BS_VOTE_INVALID, bs_vote_of(&d));
    TEST_ASSERT_FALSE(bs_needs_confirm(&d)); /* nothing to sweep over */
}

static void test_best_gains(void)
{
    uint8_t g[4];
    TEST_ASSERT_EQUAL_UINT8(3, bs_cal_best_gains(&cal, 50, 3, g));
    TEST_ASSERT_EQUAL_UINT8(10, g[0]);
    TEST_ASSERT_EQUAL_UINT8(8, g[2]);
    cal.blue[10][4].status = BS_CALPT_SATURATED; /* 512x 50 %: blue saturated */
    cal.amber[9][4].status = BS_CALPT_UNSTABLE;  /* 256x 50 %: amber unusable */
    TEST_ASSERT_EQUAL_UINT8(3, bs_cal_best_gains(&cal, 50, 3, g));
    TEST_ASSERT_EQUAL_UINT8(8, g[0]);
    TEST_ASSERT_EQUAL_UINT8(6, g[2]);
    all_points(BS_CALPT_WEAK);
    TEST_ASSERT_EQUAL_UINT8(0, bs_cal_best_gains(&cal, 50, 3, g));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_diffs_are_lit_minus_dark_and_signed);
    RUN_TEST(test_clear);
    RUN_TEST(test_cyano_needs_both_leds);
    RUN_TEST(test_algae_blue_only);
    RUN_TEST(test_amber_only_is_uncertain_amber_only);
    RUN_TEST(test_saturation_is_uncertain);
    RUN_TEST(test_near_threshold_is_uncertain);
    RUN_TEST(test_not_calibrated);
    RUN_TEST(test_no_cal_point);
    RUN_TEST(test_leakage_and_thresholds_come_from_the_point);
    RUN_TEST(test_cal_measurement_has_no_net);
    RUN_TEST(test_point_mean_and_sd);
    RUN_TEST(test_point_statuses);
    RUN_TEST(test_amber_point_checks_f6_and_f7);
    RUN_TEST(test_lookup_exact_and_interpolated);
    RUN_TEST(test_lookup_refuses);
    RUN_TEST(test_matches_needs_both_leds);
    RUN_TEST(test_summary);
    RUN_TEST(test_verdict);
    RUN_TEST(test_votes_and_confirm_trigger);
    RUN_TEST(test_best_gains);
    return UNITY_END();
}
