/* Unit tests for lib/bacteria_sensor/bs_detect.c. Run: pio test -e native -f test_detect */
#include <string.h>
#include <unity.h>

#include "bs_detect.h"

static bs_detect_cfg_t cfg; /* defaults: chl_min 200, pc_min 200, ratio_min 40 %, margin 10 % */

void setUp(void)
{
    bs_detect_default_cfg(&cfg);
}

void tearDown(void) {}

/* Build a sample measurement with the given chlorophyll and phycocyanin signals. */
static void make(bs_measurement_t *m, uint16_t chl, uint16_t pc)
{
    memset(m, 0, sizeof(*m));
    m->kind = BS_SEQ_SAMPLE;
    m->raw[BS_PHASE_DARK1][BS_CH_F8] = 100;
    m->raw[BS_PHASE_BLUE][BS_CH_F8]  = (uint16_t)(100 + chl);
    m->raw[BS_PHASE_DARK2][BS_CH_F7] = 50;
    m->raw[BS_PHASE_AMBER][BS_CH_F7] = (uint16_t)(50 + pc);
    bs_compute_diffs(m, NULL);
}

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
    bs_measurement_t m;
    bs_detection_t d;
    make(&m, 50, 30);
    bs_detect(&m, &cfg, &d);
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, d.state);
    TEST_ASSERT_EQUAL_INT32(50, d.chl);
    TEST_ASSERT_EQUAL_INT32(30, d.pc);
}

static void test_cyano(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    make(&m, 1000, 600); /* ratio 60 % */
    bs_detect(&m, &cfg, &d);
    TEST_ASSERT_EQUAL(BS_DET_CYANO, d.state);
    TEST_ASSERT_EQUAL_INT32(60, d.ratio_pct);
}

static void test_algae(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    make(&m, 1000, 100); /* chlorophyll, little phycocyanin */
    bs_detect(&m, &cfg, &d);
    TEST_ASSERT_EQUAL(BS_DET_ALGAE, d.state);
}

static void test_saturation_is_uncertain(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    make(&m, 1000, 600);
    m.sat = true;
    bs_detect(&m, &cfg, &d);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, d.state);
    TEST_ASSERT_EQUAL(BS_REASON_SATURATED, d.reason);
}

static void test_near_threshold_is_uncertain(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    make(&m, 190, 0); /* 5 % below chl_min, margin is 10 % */
    bs_detect(&m, &cfg, &d);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, d.state);
    TEST_ASSERT_EQUAL(BS_REASON_NEAR_THRESHOLD, d.reason);
}

static void test_phycocyanin_without_chlorophyll_is_uncertain(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    make(&m, 0, 500);
    bs_detect(&m, &cfg, &d);
    TEST_ASSERT_EQUAL(BS_DET_UNCERTAIN, d.state);
    TEST_ASSERT_EQUAL(BS_REASON_NO_CHLOROPHYLL, d.reason);
    TEST_ASSERT_EQUAL_INT32(BS_RATIO_CAP_PCT, d.ratio_pct);
}

static void test_blank_is_subtracted(void)
{
    bs_measurement_t m;
    bs_detection_t d;
    bs_blank_t blank;
    memset(&blank, 0, sizeof(blank));
    blank.valid = true;
    blank.diff_blue[BS_CH_F8] = 900; /* leakage seen with clean water */

    make(&m, 1000, 30);
    bs_compute_diffs(&m, &blank);
    TEST_ASSERT_TRUE(m.has_net);
    TEST_ASSERT_EQUAL_INT32(100, m.net_blue[BS_CH_F8]);

    bs_detect(&m, &cfg, &d);
    TEST_ASSERT_TRUE(d.used_blank);
    TEST_ASSERT_EQUAL_INT32(100, d.chl);
    TEST_ASSERT_EQUAL(BS_DET_CLEAR, d.state);
}

static void test_blank_measurement_has_no_net(void)
{
    bs_measurement_t m;
    bs_blank_t blank;
    memset(&blank, 0, sizeof(blank));
    blank.valid = true;
    make(&m, 1000, 30);
    m.kind = BS_SEQ_BLANK;
    bs_compute_diffs(&m, &blank);
    TEST_ASSERT_FALSE(m.has_net);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_diffs_are_lit_minus_dark_and_signed);
    RUN_TEST(test_clear);
    RUN_TEST(test_cyano);
    RUN_TEST(test_algae);
    RUN_TEST(test_saturation_is_uncertain);
    RUN_TEST(test_near_threshold_is_uncertain);
    RUN_TEST(test_phycocyanin_without_chlorophyll_is_uncertain);
    RUN_TEST(test_blank_is_subtracted);
    RUN_TEST(test_blank_measurement_has_no_net);
    return UNITY_END();
}
