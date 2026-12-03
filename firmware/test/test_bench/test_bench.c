/*
 * Tests for the whole bench firmware (bl_app + bacteria_sensor) on a fake board.
 * Run: pio test -e native -f test_bench
 */
#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "BacteriaSensor.h"
#include "bl_app.h"
#include "bs_cal.h"
#include "bs_sensor.h"
#include "fake_hw.h"

/* Large: a whole calibration prints a few hundred kB. */
static char out[2 * 1024 * 1024];
static size_t out_len;

static void capture(const char *data, size_t len)
{
    if (out_len + len < sizeof(out)) {
        memcpy(out + out_len, data, len);
        out_len += len;
        out[out_len] = '\0';
    }
}

static void clear_output(void)
{
    out_len = 0;
    out[0] = '\0';
}

static int count(const char *needle)
{
    int n = 0;
    const char *p = out;
    while ((p = strstr(p, needle)) != NULL) {
        n++;
        p += strlen(needle);
    }
    return n;
}

/* Start of the last occurrence of needle in the output, or NULL. */
static const char *last_of(const char *needle)
{
    const char *p = out;
    const char *last = NULL;
    while ((p = strstr(p, needle)) != NULL) {
        last = p;
        p += strlen(needle);
    }
    return last;
}

static void send(const char *s)
{
    for (; *s != '\0'; s++) bl_app_feed(*s);
}

static void run_ms(uint32_t ms)
{
    uint32_t i;
    for (i = 0; i < ms; i++) {
        fake.now++;
        bl_app_update(fake.now);
    }
}

/* Clean water in the box (fake values as set), then 'z' until the grid is done. */
static void calibrate(void)
{
    uint32_t i;
    send("z");
    for (i = 0; i < 600000 && bs_calibrating(); i++) run_ms(1);
    TEST_ASSERT_FALSE_MESSAGE(bs_calibrating(), "calibration did not finish");
}

/* Run until the test (first sequence plus any confirmation sweep) is over. */
static void run_test(void)
{
    uint32_t i;
    send("t");
    for (i = 0; i < 60000 && bs_sequence_running(); i++) run_ms(1);
    TEST_ASSERT_FALSE_MESSAGE(bs_sequence_running(), "test did not finish");
}

static const bs_cal_point_t *point(bs_led_t led, uint8_t gain, uint8_t duty_pct)
{
    return bs_cal_point(bs_get_calibration(), led, gain, (uint8_t)(duty_pct / 10 - 1));
}

static void boot(void)
{
    bs_config_t cfg;
    bs_default_config(&cfg);
    clear_output();
    bl_app_init(capture, &cfg);
}

void setUp(void)
{
    fake_hw_reset();
    boot();
}

void tearDown(void) {}

static void test_boot_sends_hello_then_state(void)
{
    const char *hello = strstr(out, "{\"t\":\"hello\",\"fw\":\"sensor-test\"");
    const char *state = strstr(out, "{\"t\":\"state\"");
    TEST_ASSERT_NOT_NULL(hello);
    TEST_ASSERT_NOT_NULL(state);
    TEST_ASSERT_TRUE(hello < state);
    TEST_ASSERT_NOT_NULL(strstr(out, "\"sensor_ok\":true"));
    TEST_ASSERT_EQUAL(BS_LED_OFF, fake.led);
}

static void test_blue_command(void)
{
    clear_output();
    send("b\n");
    TEST_ASSERT_EQUAL(BS_LED_BLUE, fake.led);
    TEST_ASSERT_EQUAL_UINT8(50, fake.duty);
    TEST_ASSERT_EQUAL_INT(1, count("\"t\":\"state\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"led\":\"blue\""));
    TEST_ASSERT_EQUAL_INT(0, count("\"t\":\"error\"")); /* the \n gives no error */
}

static void test_set_duty_while_on(void)
{
    send("b");
    send("pb80\n");
    TEST_ASSERT_EQUAL_UINT8(80, fake.duty);
    TEST_ASSERT_NOT_NULL(strstr(out, "\"duty\":{\"blue\":80,\"amber\":50}"));
}

static void test_plus_with_leds_off_is_error(void)
{
    clear_output();
    send("+");
    TEST_ASSERT_EQUAL_INT(1, count("\"code\":\"no_active_bank\""));
}

static void test_unknown_command(void)
{
    clear_output();
    send("q\n");
    TEST_ASSERT_EQUAL_INT(1, count("\"code\":\"unknown_command\",\"msg\":\"q\""));
}

static void test_single_reading(void)
{
    clear_output();
    send("r");
    run_ms(100);
    TEST_ASSERT_EQUAL_INT(1, count("\"t\":\"reading\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"src\":\"single\""));
}

static void test_stream_gives_several_readings(void)
{
    send("m");
    clear_output();
    run_ms(1000);
    TEST_ASSERT_TRUE(count("\"src\":\"stream\"") >= 4);
}

static void test_sequence_sends_phases_test_and_detect(void)
{
    send("t");
    clear_output();
    run_ms(3000);
    TEST_ASSERT_EQUAL_INT(1, count("\"phase\":\"dark1\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"phase\":\"amber\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"t\":\"test\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"t\":\"detect\""));
    TEST_ASSERT_EQUAL(BS_LED_OFF, fake.led);
    TEST_ASSERT_FALSE(bs_sequence_running());
    /* the last state message says not busy */
    TEST_ASSERT_NOT_NULL(last_of("{\"t\":\"state\""));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"state\""), "\"busy\":false"));
}

static void test_commands_refused_while_busy(void)
{
    send("t");
    clear_output();
    send("b");
    TEST_ASSERT_EQUAL_INT(1, count("\"code\":\"busy\""));
    send("?"); /* allowed */
    TEST_ASSERT_EQUAL_INT(1, count("\"code\":\"busy\""));
}

static void test_abort_stops_sequence(void)
{
    send("t");
    run_ms(30);
    send("x");
    clear_output();
    run_ms(3000);
    TEST_ASSERT_EQUAL_INT(0, count("\"t\":\"test\""));
    TEST_ASSERT_EQUAL(BS_LED_OFF, fake.led);
}

static void test_not_calibrated_is_uncertain(void)
{
    fake.amber_f8 = 600;
    fake.amber_f7 = 600;
    send("t");
    clear_output();
    run_ms(3000);
    TEST_ASSERT_EQUAL_INT(1, count("\"t\":\"detect\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"reason\":\"not_calibrated\""));
    TEST_ASSERT_EQUAL_INT(0, count("\"net_blue\""));
}

/* Spirulina-like: chlorophyll and phycocyanin bands up under amber, nothing under blue. */
static void cyano_sample(void)
{
    fake.amber_f8 = 600;  /* F8/F6 +200 % (chl_amber) */
    fake.amber_f7 = 600;  /* F7/F6 +60 % (pc_amber, reported only) */
}

static void test_cyano_detected(void)
{
    calibrate();
    cyano_sample();
    clear_output();
    run_test();
    /* first test, then a sweep of 2 passes x 4 duties: 9 runs */
    TEST_ASSERT_EQUAL_INT(9, count("\"t\":\"test\""));
    TEST_ASSERT_EQUAL_INT(9, count("\"t\":\"detect\""));
    TEST_ASSERT_EQUAL_INT(2, count("\"run\":1,\"runs\":9,\"pass\":0")); /* test + detect */
    TEST_ASSERT_EQUAL_INT(8, count("\"state\":\"confirm\""));
    TEST_ASSERT_EQUAL_INT(9, count("\"run_state\":\"cyano\""));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"state\":\"cyano\""));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""),
        "\"votes\":{\"clear\":0,\"algae\":0,\"cyano\":9,\"near\":0,\"invalid\":0}"));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"chl_amber\":200,\"chl_amber_min\":100"));
    TEST_ASSERT_EQUAL_INT(9, count("\"spread_amber\":["));
    TEST_ASSERT_FALSE(bs_sequence_running());
}

/* Sweep: the user's gain, both LEDs at 30, 50, 70, 100 %, then the same in reverse. */
static void test_sweep_settings_and_order(void)
{
    static const char *const expect[8] = {
        "\"pass\":1,\"gain\":\"64x\",\"fs\":18000,\"duty\":{\"blue\":30,\"amber\":30}",
        "\"pass\":1,\"gain\":\"64x\",\"fs\":18000,\"duty\":{\"blue\":50,\"amber\":50}",
        "\"pass\":1,\"gain\":\"64x\",\"fs\":18000,\"duty\":{\"blue\":70,\"amber\":70}",
        "\"pass\":1,\"gain\":\"64x\",\"fs\":18000,\"duty\":{\"blue\":100,\"amber\":100}",
        "\"pass\":2,\"gain\":\"64x\",\"fs\":18000,\"duty\":{\"blue\":100,\"amber\":100}",
        "\"pass\":2,\"gain\":\"64x\",\"fs\":18000,\"duty\":{\"blue\":70,\"amber\":70}",
        "\"pass\":2,\"gain\":\"64x\",\"fs\":18000,\"duty\":{\"blue\":50,\"amber\":50}",
        "\"pass\":2,\"gain\":\"64x\",\"fs\":18000,\"duty\":{\"blue\":30,\"amber\":30}",
    };
    const char *p;
    int i;
    calibrate();
    send("pb40\n");
    cyano_sample();
    clear_output();
    run_test();
    p = strstr(out, "\"pass\":0,\"gain\":\"64x\",\"fs\":18000,\"duty\":{\"blue\":40,\"amber\":50}");
    TEST_ASSERT_NOT_NULL(p);
    for (i = 0; i < 8; i++) {
        p = strstr(p + 1, expect[i]);
        TEST_ASSERT_NOT_NULL_MESSAGE(p, expect[i]);
    }
    TEST_ASSERT_EQUAL_INT(0, count("\"gain\":\"128x\""));
    /* user settings untouched afterwards */
    TEST_ASSERT_EQUAL_UINT8(7, bs_get_gain_index());
    TEST_ASSERT_EQUAL_UINT8(7, fake.gain_index);
    TEST_ASSERT_EQUAL_UINT8(40, bs_get_duty(BS_LED_BLUE));
    TEST_ASSERT_EQUAL(BS_LED_OFF, fake.led);
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"state\""), "\"busy\":false"));
}

/* Only duties calibrated at the user's gain are swept: at 256x, 70 % and up saturate. */
static void test_sweep_skips_uncalibrated_duties(void)
{
    calibrate();
    send("G");
    send("G");
    cyano_sample();
    clear_output();
    run_test();
    TEST_ASSERT_EQUAL_INT(5, count("\"t\":\"test\"")); /* first + 2 x (30, 50) */
    TEST_ASSERT_EQUAL_INT(0, count("\"duty\":{\"blue\":70"));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"state\":\"cyano\""));
}

/* The bench problem: a shinier or darker sample is not a detection. */
static void test_reflection_change_is_not_a_signal(void)
{
    calibrate();
    fake.refl_pct = 160; /* e.g. a reflective sheet: every channel 1.6x */
    clear_output();
    run_test();
    TEST_ASSERT_EQUAL_INT(1, count("\"t\":\"test\""));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"state\":\"clear\""));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"refl_blue\":160"));
    fake.refl_pct = 60;
    clear_output();
    run_test();
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"state\":\"clear\""));
}

/* Green algae only (chlorella-like): reported as algae, no sweep, never cyano. */
static void test_other_algae_need_no_sweep(void)
{
    calibrate();
    fake.blue_f8 = 1000;  /* F8/F3 +100 % */
    fake.amber_f8 = 150;  /* F8/F6 +50 %: amber excites a little of their chlorophyll */
    clear_output();
    run_test();
    TEST_ASSERT_EQUAL_INT(1, count("\"t\":\"test\""));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"state\":\"algae\""));
}

/* Moving water: the reflected light jumps between readings. No answer, never a false cyano. */
static void test_moving_water_gives_no_answer(void)
{
    calibrate();
    fake.wobble_pct = 10; /* +/- 10 %: spread 20 % within each phase */
    clear_output();
    run_test();
    TEST_ASSERT_EQUAL_INT(9, count("\"t\":\"detect\""));
    TEST_ASSERT_EQUAL_INT(9, count("\"run_reason\":\"moving\""));
    TEST_ASSERT_EQUAL_INT(0, count("\"run_state\":\"cyano\""));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"reason\":\"few_valid\""));
    /* still water again: a normal answer */
    fake.wobble_pct = 0;
    clear_output();
    run_test();
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"state\":\"clear\""));
}

static void test_low_reflection_needs_no_sweep(void)
{
    calibrate();
    fake.refl_pct = 10;
    cyano_sample();
    clear_output();
    run_test();
    TEST_ASSERT_EQUAL_INT(1, count("\"t\":\"test\""));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"reason\":\"low_reflection\""));
}

static void test_clear_needs_no_sweep(void)
{
    calibrate();
    clear_output();
    run_test();
    TEST_ASSERT_EQUAL_INT(1, count("\"t\":\"test\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"state\":\"clear\""));
    TEST_ASSERT_EQUAL_INT(2, count("\"run\":1,\"runs\":1,\"pass\":0")); /* test + detect */
}

static void test_rise_shows_a_changing_signal(void)
{
    calibrate();
    clear_output();
    run_test();
    TEST_ASSERT_EQUAL_INT(1, count("\"rise_blue\":[0,0,0,0,0,0,0,0,0,0]"));
    fake.ramp = 10; /* F8 grows by 10 per reading while blue is on: 4 samples -> +30 */
    clear_output();
    run_test();
    TEST_ASSERT_TRUE(count("\"rise_blue\":[0,0,0,0,0,0,0,30,0,0]") >= 1);
}

/* Fake light at 64x and 100 %: F3 / F6 5000, F8 / F7 1000 (reflection). x2 per gain step. */
static void test_calibration_walks_the_grid(void)
{
    clear_output();
    calibrate();
    TEST_ASSERT_TRUE(bs_has_calibration());
    TEST_ASSERT_EQUAL_INT(1, count("{\"t\":\"cal\",\"src\":\"run\",\"ok\":true"));
    TEST_ASSERT_EQUAL_INT(1, count("\"saved\":true"));
    TEST_ASSERT_EQUAL_INT(0, count("\"t\":\"detect\""));

    /* Saturated from 75 % of fs (13500): 256x stops after 70 %, 512x after 40 %.
       101 measured steps. */
    TEST_ASSERT_EQUAL_INT(2 * 101, count("{\"t\":\"calpt\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"step\":1,\"steps\":110,\"run\":1,\"runs\":5,\"pct\":0"));
    /* last measured step: 512x 40 % (step 104); the steps after it were skipped */
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"test\""), "\"step\":104,\"steps\":110"));

    /* 64x, 50 %: F8 reflection 1000 * 0.5 = 500 */
    TEST_ASSERT_EQUAL(BS_CALPT_OK, point(BS_LED_BLUE, 7, 50)->status);
    TEST_ASSERT_EQUAL_INT16(500, point(BS_LED_BLUE, 7, 50)->mean[BS_CH_F8]);
    TEST_ASSERT_EQUAL_INT16(500, point(BS_LED_AMBER, 7, 50)->mean[BS_CH_F7]);
    /* 512x, 30 %: 1000 * 0.3 * 8 = 2400 (F3 12000: below the 75 % limit) */
    TEST_ASSERT_EQUAL_INT16(2400, point(BS_LED_BLUE, 10, 30)->mean[BS_CH_F8]);
    TEST_ASSERT_EQUAL_INT16(150, point(BS_LED_AMBER, 7, 50)->mean[BS_CH_F8]);
    TEST_ASSERT_EQUAL(BS_CALPT_SATURATED, point(BS_LED_BLUE, 10, 40)->status); /* F3 16000 */
    /* 0.5x, 10 %: F3 only ~4 counts: weak. 4x, 10 %: F3 62: usable */
    TEST_ASSERT_EQUAL(BS_CALPT_WEAK, point(BS_LED_BLUE, 0, 10)->status);
    TEST_ASSERT_EQUAL(BS_CALPT_OK, point(BS_LED_BLUE, 3, 10)->status);
    /* saturated, and the skipped duties above it marked saturated too */
    TEST_ASSERT_EQUAL(BS_CALPT_SATURATED, point(BS_LED_AMBER, 9, 70)->status);
    TEST_ASSERT_EQUAL(BS_CALPT_SATURATED, point(BS_LED_AMBER, 9, 100)->status);
    TEST_ASSERT_EQUAL(BS_CALPT_OK, point(BS_LED_AMBER, 9, 60)->status);
    TEST_ASSERT_EQUAL(BS_CALPT_SATURATED, point(BS_LED_BLUE, 10, 100)->status);

    /* summary grid: 0.5x row, weak at 10..70 % */
    TEST_ASSERT_EQUAL_INT(1, count("\"blue\":[\"wwwwwwwooo\",\"wwwooooooo\",\"wooooooooo\""));
    TEST_ASSERT_EQUAL_INT(2, count("\"oooooossss\",\"ooosssssss\"")); /* blue and amber */
    /* the gain is back where it was */
    TEST_ASSERT_EQUAL_UINT8(7, bs_get_gain_index());
    TEST_ASSERT_EQUAL_UINT8(7, fake.gain_index);
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"state\""), "\"cal\":true,\"cal_match\":true"));
}

static void test_calibrated_sample_has_net(void)
{
    calibrate();
    clear_output();
    send("t");
    run_ms(3000);
    TEST_ASSERT_EQUAL_INT(1, count("\"net_blue\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"state\":\"clear\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"cal\":true,\"run\":1,\"runs\":1,\"pass\":0"));
}

static void test_settings_can_change_after_calibration(void)
{
    calibrate();
    send("pb80\n");
    send("G");
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"state\""), "\"cal\":true,\"cal_match\":true"));
    clear_output();
    send("t");
    run_ms(3000);
    TEST_ASSERT_EQUAL_INT(1, count("\"net_blue\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"state\":\"clear\""));
}

static void test_duty_between_steps_is_interpolated(void)
{
    calibrate();
    send("pa55\n"); /* between 50 % and 60 % */
    TEST_ASSERT_TRUE(bs_calibration_matches());
    fake.amber_f7 = 0;
    clear_output();
    send("t");
    run_ms(3000);
    /* F7 at 55 %: 550, blank interpolated (500 + 600) / 2 = 550: net 0 */
    TEST_ASSERT_EQUAL_INT(1, count("\"state\":\"clear\""));
}

static void test_no_cal_point_below_ten_percent(void)
{
    calibrate();
    send("pb5\n");
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"state\""), "\"cal\":true,\"cal_match\":false"));
    clear_output();
    run_test();
    /* the first test has no point; the sweep uses calibrated settings and finds clean water */
    TEST_ASSERT_EQUAL_INT(1, count("\"run_reason\":\"no_cal_point\""));
    TEST_ASSERT_EQUAL_INT(8, count("\"net_blue\""));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"state\":\"clear\""));
    TEST_ASSERT_EQUAL_UINT8(5, bs_get_duty(BS_LED_BLUE));
}

static void test_calibrating_shows_in_state(void)
{
    clear_output();
    send("z");
    TEST_ASSERT_TRUE(bs_calibrating());
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"state\""), "\"busy\":true"));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"state\""), "\"calibrating\":true"));
    run_ms(200000);
    TEST_ASSERT_FALSE(bs_calibrating());
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"state\""), "\"calibrating\":false"));
}

static void test_pc_band_alone_is_not_cyano(void)
{
    calibrate();
    fake.amber_f7 = 2000; /* F7 up, F8 not: not cyanobacteria */
    clear_output();
    run_test();
    TEST_ASSERT_EQUAL_INT(1, count("\"t\":\"detect\""));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"state\":\"clear\""));
    TEST_ASSERT_EQUAL(BS_LED_OFF, fake.led);
}

static void test_runs_that_disagree_are_inconsistent(void)
{
    int i;
    calibrate();
    cyano_sample();
    clear_output();
    send("t");
    /* first test + pass 1 (5 runs) cyano, then the signal is gone for pass 2 (4 runs) */
    for (i = 0; i < 60000 && count("\"t\":\"detect\"") < 5; i++) run_ms(1);
    fake.amber_f8 = 0;
    for (i = 0; i < 60000 && bs_sequence_running(); i++) run_ms(1);
    TEST_ASSERT_EQUAL_INT(9, count("\"t\":\"detect\""));
    TEST_ASSERT_EQUAL_INT(5, count("\"run_state\":\"cyano\""));
    TEST_ASSERT_NOT_NULL(strstr(last_of("{\"t\":\"detect\""), "\"reason\":\"inconsistent\""));
}

static void test_abort_during_sweep_keeps_settings(void)
{
    int i;
    calibrate();
    cyano_sample();
    send("t");
    for (i = 0; i < 60000 && count("\"pass\":1,\"gain\":\"64x\",\"fs\":18000,\"duty\":{\"blue\":70") == 0; i++) run_ms(1);
    TEST_ASSERT_TRUE(bs_sequence_running());
    send("x");
    TEST_ASSERT_FALSE(bs_sequence_running());
    TEST_ASSERT_EQUAL_UINT8(7, bs_get_gain_index());
    TEST_ASSERT_EQUAL_UINT8(7, fake.gain_index);
    TEST_ASSERT_EQUAL_UINT8(50, bs_get_duty(BS_LED_BLUE));
    TEST_ASSERT_EQUAL(BS_LED_OFF, fake.led);
}

static void test_calibration_survives_reboot(void)
{
    calibrate();
    boot(); /* fake flash is kept */
    TEST_ASSERT_TRUE(bs_has_calibration());
    TEST_ASSERT_TRUE(bs_calibration_matches());
    TEST_ASSERT_EQUAL_INT16(500, point(BS_LED_BLUE, 7, 50)->mean[BS_CH_F8]);
    TEST_ASSERT_EQUAL_INT(1, count("{\"t\":\"cal\",\"src\":\"stored\",\"ok\":true"));
    TEST_ASSERT_EQUAL_INT(0, count("{\"t\":\"calpt\"")); /* the table only on 'k' */
    TEST_ASSERT_TRUE(strstr(out, "{\"t\":\"state\"") < strstr(out, "{\"t\":\"cal\""));
}

static void test_k_sends_the_table(void)
{
    calibrate();
    clear_output();
    send("k");
    run_ms(10000);
    TEST_ASSERT_EQUAL_INT(2 * 101, count("{\"t\":\"calpt\""));
    TEST_ASSERT_EQUAL_INT(1, count("{\"t\":\"cal\",\"src\":\"stored\""));
    TEST_ASSERT_EQUAL_INT(1, count("{\"t\":\"calpt\",\"led\":\"blue\",\"gain\":\"64x\",\"duty\":50,\"status\":\"ok\",\"min_pct\":40,"));
    TEST_ASSERT_EQUAL_INT(1, count("{\"t\":\"calpt\",\"led\":\"amber\",\"gain\":\"64x\",\"duty\":50,\"status\":\"ok\",\"min_pct\":100,"));
}

static void test_k_without_calibration_is_error(void)
{
    clear_output();
    send("k");
    TEST_ASSERT_EQUAL_INT(1, count("\"code\":\"bad_argument\""));
}

static void test_clear_calibration_also_clears_flash(void)
{
    calibrate();
    send("Z");
    TEST_ASSERT_FALSE(bs_has_calibration());
    boot();
    TEST_ASSERT_FALSE(bs_has_calibration());
    TEST_ASSERT_EQUAL_INT(0, count("\"t\":\"cal\""));
}

static void test_unstable_points_are_not_used(void)
{
    fake.jitter = 100; /* noise ~110: above 10 % of 500 (64x, 50 %), not of 2400 (512x, 30 %) */
    calibrate();
    TEST_ASSERT_TRUE(bs_has_calibration()); /* bright points are still fine */
    TEST_ASSERT_EQUAL(BS_CALPT_UNSTABLE, point(BS_LED_BLUE, 7, 50)->status);
    TEST_ASSERT_FALSE(bs_calibration_matches());
}

static void test_failed_calibration_keeps_old(void)
{
    calibrate();
    fake.ambient = 10000; /* lid open: dark Clear above half of fs everywhere */
    clear_output();
    calibrate();
    TEST_ASSERT_EQUAL_INT(1, count("\"ok\":false,\"reason\":\"ambient_light\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"saved\":false"));
    TEST_ASSERT_TRUE(bs_has_calibration()); /* the first one is back */
    TEST_ASSERT_EQUAL_INT16(500, point(BS_LED_BLUE, 7, 50)->mean[BS_CH_F8]);
    TEST_ASSERT_EQUAL_UINT8(7, fake.gain_index);
}

static void test_abort_during_calibration_restores_old(void)
{
    calibrate();
    send("pb80\n");
    send("z");
    run_ms(5000);
    TEST_ASSERT_TRUE(bs_calibrating());
    send("x");
    clear_output();
    run_ms(3000);
    TEST_ASSERT_EQUAL_INT(0, count("\"t\":\"cal\""));
    TEST_ASSERT_FALSE(bs_calibrating());
    TEST_ASSERT_TRUE(bs_has_calibration());
    TEST_ASSERT_TRUE(bs_calibration_matches());
    TEST_ASSERT_EQUAL_UINT8(7, bs_get_gain_index());
    TEST_ASSERT_EQUAL_UINT8(7, fake.gain_index);
}

static void test_sensor_missing_at_boot(void)
{
    fake_hw_reset();
    fake.sensor_present = false;
    boot();
    TEST_ASSERT_NOT_NULL(strstr(out, "\"sensor_ok\":false"));
    clear_output();
    send("r");
    TEST_ASSERT_EQUAL_INT(1, count("\"code\":\"sensor_missing\""));
}

static void test_sensor_timeout_during_sequence(void)
{
    send("t");
    run_ms(25);
    fake.sensor_present = false;
    clear_output();
    run_ms(2000);
    TEST_ASSERT_EQUAL_INT(1, count("\"code\":\"sensor_timeout\""));
    TEST_ASSERT_FALSE(bs_sensor_ok());
    TEST_ASSERT_EQUAL(BS_LED_OFF, fake.led);
}

/* ------------------------------------------------------------------ BacteriaSensor.h */
/* The boat's interface: the same engine, driven through the easy functions only. */

static void easy_calibrate(void)
{
    TEST_ASSERT_TRUE(bacteria_begin());
    TEST_ASSERT_FALSE(bacteria_is_calibrated());
    TEST_ASSERT_TRUE(bacteria_run_calibration());
    TEST_ASSERT_TRUE(bacteria_is_calibrated());
    TEST_ASSERT_EQUAL_INT(100, bacteria_calibration_progress());
}

static void test_easy_finds_cyanobacteria(void)
{
    bacteria_result_t r;
    easy_calibrate();
    cyano_sample();
    r = bacteria_run_test();
    TEST_ASSERT_EQUAL(BACTERIA_CYANO_FOUND, r.answer);
    TEST_ASSERT_EQUAL_STRING("Cyanobacteria likely", r.text);
    TEST_ASSERT_EQUAL_STRING("", r.reason);
    TEST_ASSERT_EQUAL_INT(9, r.runs);
    TEST_ASSERT_EQUAL_INT(9, r.runs_cyano);
    TEST_ASSERT_EQUAL_INT(200, r.cyano_signal_pct);
    TEST_ASSERT_EQUAL_INT(100, r.cyano_threshold_pct);
    TEST_ASSERT_FALSE(r.other_algae);
    TEST_ASSERT_TRUE(r.duration_ms > 0 && r.duration_ms < 30000 /* fake readings are fast */);
    TEST_ASSERT_EQUAL(BS_LED_OFF, fake.led);
    /* the boat settings: 64x, both LEDs at 100 % for the first run */
    TEST_ASSERT_EQUAL_UINT8(7, fake.gain_index);
    TEST_ASSERT_EQUAL_UINT8(100, bs_get_duty(BS_LED_BLUE));
}

static void test_easy_clean_and_other_algae(void)
{
    bacteria_result_t r;
    easy_calibrate();
    r = bacteria_run_test();
    TEST_ASSERT_EQUAL(BACTERIA_NO_CYANO, r.answer);
    TEST_ASSERT_EQUAL_INT(1, r.runs);            /* nothing seen: no confirmation runs */
    TEST_ASSERT_FALSE(r.other_algae);
    fake.blue_f8 = 1000;                         /* green algae only */
    r = bacteria_run_test();
    TEST_ASSERT_EQUAL(BACTERIA_NO_CYANO, r.answer);
    TEST_ASSERT_TRUE(r.other_algae);
}

static void test_easy_non_blocking(void)
{
    bacteria_result_t r;
    int i;
    easy_calibrate();
    cyano_sample();
    TEST_ASSERT_TRUE(bacteria_start_test());
    TEST_ASSERT_TRUE(bacteria_is_busy());
    TEST_ASSERT_FALSE(bacteria_start_test());    /* already running */
    TEST_ASSERT_FALSE(bacteria_get_result(&r));
    for (i = 0; i < 60000 && !bacteria_get_result(&r); i++) {
        fake.now++;
        bacteria_update();
    }
    TEST_ASSERT_EQUAL(BACTERIA_CYANO_FOUND, r.answer);
    TEST_ASSERT_FALSE(bacteria_get_result(&r));  /* handed out once */
    TEST_ASSERT_FALSE(bacteria_is_busy());
}

static void test_easy_not_calibrated(void)
{
    bacteria_result_t r;
    TEST_ASSERT_TRUE(bacteria_begin());
    r = bacteria_run_test();
    TEST_ASSERT_EQUAL(BACTERIA_UNCERTAIN, r.answer);
    TEST_ASSERT_EQUAL_STRING("not_calibrated", r.reason);
}

static void test_easy_moving_water(void)
{
    bacteria_result_t r;
    easy_calibrate();
    cyano_sample();
    fake.wobble_pct = 10;
    r = bacteria_run_test();
    TEST_ASSERT_EQUAL(BACTERIA_UNCERTAIN, r.answer);
    TEST_ASSERT_EQUAL_STRING("moving", r.reason);  /* not "few_valid" */
    TEST_ASSERT_EQUAL_INT(0, r.runs_cyano);
}

static void test_easy_sensor_missing(void)
{
    bacteria_result_t r;
    fake.sensor_present = false;
    TEST_ASSERT_FALSE(bacteria_begin());
    TEST_ASSERT_FALSE(bacteria_sensor_found());
    r = bacteria_run_test();
    TEST_ASSERT_EQUAL(BACTERIA_UNCERTAIN, r.answer);
    TEST_ASSERT_EQUAL_STRING("sensor_error", r.reason);
    TEST_ASSERT_FALSE(bacteria_start_calibration());
}

static void test_easy_sensor_lost_during_test(void)
{
    bacteria_result_t r;
    int i;
    easy_calibrate();
    TEST_ASSERT_TRUE(bacteria_start_test());
    for (i = 0; i < 100; i++) { fake.now++; bacteria_update(); }
    fake.sensor_present = false;
    for (i = 0; i < 5000 && !bacteria_get_result(&r); i++) { fake.now++; bacteria_update(); }
    TEST_ASSERT_EQUAL(BACTERIA_UNCERTAIN, r.answer);
    TEST_ASSERT_EQUAL_STRING("sensor_error", r.reason);
    TEST_ASSERT_EQUAL(BS_LED_OFF, fake.led);
}

static void test_easy_stop(void)
{
    bacteria_result_t r;
    int i;
    easy_calibrate();
    cyano_sample();
    TEST_ASSERT_TRUE(bacteria_start_test());
    for (i = 0; i < 30; i++) { fake.now++; bacteria_update(); }   /* still in the first run */
    TEST_ASSERT_TRUE(bacteria_is_busy());
    bacteria_stop();
    TEST_ASSERT_FALSE(bacteria_is_busy());
    TEST_ASSERT_EQUAL(BS_LED_OFF, fake.led);
    for (i = 0; i < 3000; i++) { fake.now++; bacteria_update(); }
    TEST_ASSERT_FALSE(bacteria_get_result(&r));  /* a stopped test gives no result */
}

static void test_easy_calibration_non_blocking(void)
{
    bool passed = false;
    int i, last = -1;
    TEST_ASSERT_TRUE(bacteria_begin());
    TEST_ASSERT_TRUE(bacteria_start_calibration());
    for (i = 0; i < 600000 && !bacteria_get_calibration_result(&passed); i++) {
        fake.now++;
        bacteria_update();
        TEST_ASSERT_TRUE(bacteria_calibration_progress() >= last); /* only goes up */
        last = bacteria_calibration_progress();
    }
    TEST_ASSERT_TRUE(passed);
    TEST_ASSERT_TRUE(bacteria_is_calibrated());
    /* kept after a restart */
    TEST_ASSERT_TRUE(bacteria_begin());
    TEST_ASSERT_TRUE(bacteria_is_calibrated());
}

/* ------------------------------------------------------------------ BacteriaSensor.h advanced */

static void test_adv_led_test_and_single_reading(void)
{
    bacteria_status_t s;
    bacteria_reading_t r;
    TEST_ASSERT_TRUE(bacteria_begin());
    TEST_ASSERT_TRUE(bacteria_set_led(BACTERIA_LED_BLUE, 50));
    TEST_ASSERT_EQUAL(BS_LED_BLUE, fake.led);
    TEST_ASSERT_EQUAL_UINT8(50, fake.duty);
    bacteria_get_status(&s);
    TEST_ASSERT_EQUAL(BACTERIA_LED_BLUE, s.led);
    TEST_ASSERT_EQUAL_INT(50, s.led_power_pct);
    TEST_ASSERT_EQUAL_INT(100, s.test_power_pct);    /* the LED test does not change tests */

    TEST_ASSERT_TRUE(bacteria_run_reading(&r));
    TEST_ASSERT_EQUAL_STRING("single", r.source);
    TEST_ASSERT_EQUAL_STRING("", r.phase);
    TEST_ASSERT_EQUAL(BACTERIA_LED_BLUE, r.led);
    TEST_ASSERT_EQUAL_INT(50, r.led_power_pct);
    TEST_ASSERT_EQUAL_INT(7, r.gain_index);
    TEST_ASSERT_EQUAL_UINT16(2600, r.ch[2]);          /* F3: 5000 x 50 % + dark 100 */
    TEST_ASSERT_FALSE(r.saturated[2]);
    TEST_ASSERT_EQUAL_INT(18000, r.full_scale);

    /* non-blocking: request, then it arrives through bacteria_get_reading() */
    TEST_ASSERT_TRUE(bacteria_set_led(BACTERIA_LED_AMBER, 20));
    TEST_ASSERT_TRUE(bacteria_read_now());
    while (!bacteria_get_reading(&r)) { fake.now++; bacteria_update(); }
    TEST_ASSERT_EQUAL(BACTERIA_LED_AMBER, r.led);
    TEST_ASSERT_EQUAL_UINT16(1100, r.ch[5]);          /* F6: 5000 x 20 % + 100 */

    TEST_ASSERT_TRUE(bacteria_set_led(BACTERIA_LED_OFF, 0));
    TEST_ASSERT_EQUAL(BS_LED_OFF, fake.led);
    TEST_ASSERT_EQUAL_UINT8(100, bs_get_duty(BS_LED_BLUE));  /* test power is back */
    TEST_ASSERT_EQUAL_UINT8(100, bs_get_duty(BS_LED_AMBER));
}

static void test_adv_refused_while_busy(void)
{
    bacteria_reading_t r;
    easy_calibrate();
    TEST_ASSERT_TRUE(bacteria_start_test());
    TEST_ASSERT_FALSE(bacteria_set_led(BACTERIA_LED_BLUE, 50));
    TEST_ASSERT_FALSE(bacteria_read_now());
    TEST_ASSERT_FALSE(bacteria_run_reading(&r));
    TEST_ASSERT_FALSE(bacteria_set_gain(8));
    TEST_ASSERT_FALSE(bacteria_set_test_power(50));
    TEST_ASSERT_FALSE(bacteria_clear_calibration());
    TEST_ASSERT_TRUE(bacteria_is_calibrated());
}

static void test_adv_runs_and_readings_during_test(void)
{
    bacteria_run_t run, first;
    bacteria_reading_t r;
    bacteria_result_t res;
    int runs = 0, readings = 0, i;
    bool seen_amber = false;

    easy_calibrate();
    cyano_sample();
    /* an LED test before the test: the test still uses its own power and turns the LED off */
    TEST_ASSERT_TRUE(bacteria_set_led(BACTERIA_LED_AMBER, 20));
    TEST_ASSERT_TRUE(bacteria_start_test());
    for (i = 0; i < 60000 && !bacteria_get_result(&res); i++) {
        fake.now++;
        bacteria_update();
        if (bacteria_get_reading(&r)) {
            readings++;
            TEST_ASSERT_EQUAL_STRING("test", r.source);
            if (strcmp(r.phase, "amber") == 0) seen_amber = true;
        }
        if (bacteria_get_run(&run)) {
            if (runs == 0) first = run;
            runs++;
        }
    }
    TEST_ASSERT_EQUAL(BACTERIA_CYANO_FOUND, res.answer);
    TEST_ASSERT_EQUAL_INT(9, runs);
    TEST_ASSERT_EQUAL_INT(4 * 9, readings);          /* 4 phases per run */
    TEST_ASSERT_TRUE(seen_amber);

    TEST_ASSERT_EQUAL_INT(1, first.run);
    TEST_ASSERT_EQUAL_INT(0, first.pass);
    TEST_ASSERT_EQUAL_INT(100, first.led_power_blue_pct);  /* test power, not the LED test's */
    TEST_ASSERT_EQUAL(BACTERIA_CYANO_FOUND, first.answer);

    TEST_ASSERT_EQUAL_INT(9, run.run);
    TEST_ASSERT_EQUAL_INT(9, run.runs_planned);
    TEST_ASSERT_EQUAL_INT(2, run.pass);
    TEST_ASSERT_EQUAL_INT(30, run.led_power_amber_pct); /* the sweep ends at 30 % */
    TEST_ASSERT_TRUE(run.calibrated);
    TEST_ASSERT_EQUAL_INT(200, run.cyano_signal_pct);
    TEST_ASSERT_EQUAL_INT(100, run.cyano_threshold_pct);
    TEST_ASSERT_EQUAL_INT(60, run.pc_signal_pct);
    TEST_ASSERT_EQUAL_INT(100, run.light_back_amber_pct);
    TEST_ASSERT_EQUAL_INT(0, run.moving_amber_pct);
    TEST_ASSERT_EQUAL_STRING("", run.reason);
    TEST_ASSERT_TRUE(run.amber[5] > run.dark2[5]);    /* F6 lit by amber */
    TEST_ASSERT_EQUAL(BS_LED_OFF, fake.led);
}

static void test_adv_gain_and_test_power(void)
{
    bacteria_status_t s;
    bacteria_run_t run;
    bacteria_result_t res;
    easy_calibrate();
    TEST_ASSERT_TRUE(bacteria_set_gain(8));              /* 128x */
    TEST_ASSERT_TRUE(bacteria_set_test_power(50));
    TEST_ASSERT_FALSE(bacteria_set_gain(11));
    TEST_ASSERT_FALSE(bacteria_set_test_power(5));
    bacteria_get_status(&s);
    TEST_ASSERT_EQUAL_INT(8, s.gain_index);
    TEST_ASSERT_EQUAL_INT(50, s.test_power_pct);
    TEST_ASSERT_TRUE(s.calibration_covers);
    TEST_ASSERT_EQUAL_UINT8(8, fake.gain_index);

    res = bacteria_run_test();
    TEST_ASSERT_EQUAL(BACTERIA_NO_CYANO, res.answer);
    TEST_ASSERT_TRUE(bacteria_get_run(&run));
    TEST_ASSERT_EQUAL_INT(8, run.gain_index);
    TEST_ASSERT_EQUAL_INT(50, run.led_power_blue_pct);

    TEST_ASSERT_TRUE(bacteria_set_gain(10));             /* 512x: 50 % saturates in the fake */
    TEST_ASSERT_FALSE(bacteria_is_calibrated());
}

static void test_adv_calibration_details(void)
{
    bacteria_cal_summary_t sum;
    bacteria_cal_point_t pt;
    easy_calibrate();
    bacteria_get_calibration_summary(&sum);
    TEST_ASSERT_TRUE(sum.stored);
    TEST_ASSERT_EQUAL_STRING("wwwwwwwooo", sum.blue[0]);
    TEST_ASSERT_EQUAL_STRING("oooooossss", sum.blue[9]);
    TEST_ASSERT_EQUAL_STRING("ooosssssss", sum.amber[10]);
    TEST_ASSERT_EQUAL_INT(88, sum.usable_blue);

    TEST_ASSERT_TRUE(bacteria_get_calibration_point(BACTERIA_LED_BLUE, 7, 50, &pt));
    TEST_ASSERT_EQUAL_STRING("ok", pt.status);
    TEST_ASSERT_EQUAL_INT(40, pt.threshold_pct);
    TEST_ASSERT_EQUAL_INT16(500, pt.blank[7]);           /* F8 under blue */
    TEST_ASSERT_TRUE(bacteria_get_calibration_point(BACTERIA_LED_AMBER, 7, 50, &pt));
    TEST_ASSERT_EQUAL_INT(100, pt.threshold_pct);
    TEST_ASSERT_TRUE(bacteria_get_calibration_point(BACTERIA_LED_BLUE, 10, 100, &pt));
    TEST_ASSERT_EQUAL_STRING("saturated", pt.status);
    TEST_ASSERT_EQUAL_INT(0, pt.threshold_pct);
    TEST_ASSERT_FALSE(bacteria_get_calibration_point(BACTERIA_LED_BLUE, 7, 55, &pt));
    TEST_ASSERT_FALSE(bacteria_get_calibration_point(BACTERIA_LED_OFF, 7, 50, &pt));
    TEST_ASSERT_FALSE(bacteria_get_calibration_point(BACTERIA_LED_BLUE, 11, 50, &pt));

    TEST_ASSERT_TRUE(bacteria_clear_calibration());
    bacteria_get_calibration_summary(&sum);
    TEST_ASSERT_FALSE(sum.stored);
    TEST_ASSERT_FALSE(bacteria_is_calibrated());
}

static void test_adv_calibration_live_data(void)
{
    bacteria_reading_t r;
    bacteria_cal_summary_t sum;
    bacteria_status_t s;
    bool passed = false, seen_cal_reading = false;
    int i;
    TEST_ASSERT_TRUE(bacteria_begin());
    TEST_ASSERT_TRUE(bacteria_start_calibration());
    for (i = 0; i < 600000 && !bacteria_get_calibration_result(&passed); i++) {
        fake.now++;
        bacteria_update();
        if (bacteria_get_reading(&r) && strcmp(r.source, "calibration") == 0) seen_cal_reading = true;
        if (i == 20000) {                                 /* part way: rows filling in */
            bacteria_get_status(&s);
            TEST_ASSERT_TRUE(s.calibrating);
            TEST_ASSERT_TRUE(s.calibration_progress > 0 && s.calibration_progress < 100);
            bacteria_get_calibration_summary(&sum);
            TEST_ASSERT_EQUAL_CHAR('w', sum.blue[0][0]);  /* measured already */
            TEST_ASSERT_EQUAL_CHAR('-', sum.blue[10][0]); /* not yet */
        }
    }
    TEST_ASSERT_TRUE(passed);
    TEST_ASSERT_TRUE(seen_cal_reading);
}

static void test_adv_names(void)
{
    TEST_ASSERT_EQUAL_STRING("F8", bacteria_channel_name(7));
    TEST_ASSERT_EQUAL_INT(680, bacteria_channel_nm(7));
    TEST_ASSERT_EQUAL_STRING("Clear", bacteria_channel_name(8));
    TEST_ASSERT_EQUAL_STRING("?", bacteria_channel_name(10));
    TEST_ASSERT_EQUAL_STRING("64x", bacteria_gain_name(7));
    TEST_ASSERT_EQUAL_STRING("0.5x", bacteria_gain_name(0));
    TEST_ASSERT_EQUAL_STRING("?", bacteria_gain_name(11));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_boot_sends_hello_then_state);
    RUN_TEST(test_blue_command);
    RUN_TEST(test_set_duty_while_on);
    RUN_TEST(test_plus_with_leds_off_is_error);
    RUN_TEST(test_unknown_command);
    RUN_TEST(test_single_reading);
    RUN_TEST(test_stream_gives_several_readings);
    RUN_TEST(test_sequence_sends_phases_test_and_detect);
    RUN_TEST(test_commands_refused_while_busy);
    RUN_TEST(test_abort_stops_sequence);
    RUN_TEST(test_not_calibrated_is_uncertain);
    RUN_TEST(test_cyano_detected);
    RUN_TEST(test_sweep_settings_and_order);
    RUN_TEST(test_sweep_skips_uncalibrated_duties);
    RUN_TEST(test_reflection_change_is_not_a_signal);
    RUN_TEST(test_other_algae_need_no_sweep);
    RUN_TEST(test_moving_water_gives_no_answer);
    RUN_TEST(test_low_reflection_needs_no_sweep);
    RUN_TEST(test_clear_needs_no_sweep);
    RUN_TEST(test_rise_shows_a_changing_signal);
    RUN_TEST(test_calibration_walks_the_grid);
    RUN_TEST(test_calibrated_sample_has_net);
    RUN_TEST(test_settings_can_change_after_calibration);
    RUN_TEST(test_duty_between_steps_is_interpolated);
    RUN_TEST(test_no_cal_point_below_ten_percent);
    RUN_TEST(test_calibrating_shows_in_state);
    RUN_TEST(test_pc_band_alone_is_not_cyano);
    RUN_TEST(test_runs_that_disagree_are_inconsistent);
    RUN_TEST(test_abort_during_sweep_keeps_settings);
    RUN_TEST(test_calibration_survives_reboot);
    RUN_TEST(test_k_sends_the_table);
    RUN_TEST(test_k_without_calibration_is_error);
    RUN_TEST(test_clear_calibration_also_clears_flash);
    RUN_TEST(test_unstable_points_are_not_used);
    RUN_TEST(test_failed_calibration_keeps_old);
    RUN_TEST(test_abort_during_calibration_restores_old);
    RUN_TEST(test_sensor_missing_at_boot);
    RUN_TEST(test_sensor_timeout_during_sequence);
    RUN_TEST(test_easy_finds_cyanobacteria);
    RUN_TEST(test_easy_clean_and_other_algae);
    RUN_TEST(test_easy_non_blocking);
    RUN_TEST(test_easy_not_calibrated);
    RUN_TEST(test_easy_moving_water);
    RUN_TEST(test_easy_sensor_missing);
    RUN_TEST(test_easy_sensor_lost_during_test);
    RUN_TEST(test_easy_stop);
    RUN_TEST(test_easy_calibration_non_blocking);
    RUN_TEST(test_adv_led_test_and_single_reading);
    RUN_TEST(test_adv_refused_while_busy);
    RUN_TEST(test_adv_runs_and_readings_during_test);
    RUN_TEST(test_adv_gain_and_test_power);
    RUN_TEST(test_adv_calibration_details);
    RUN_TEST(test_adv_calibration_live_data);
    RUN_TEST(test_adv_names);
    return UNITY_END();
}
