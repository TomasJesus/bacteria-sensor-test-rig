/*
 * Tests for the whole bench firmware (bl_app + bacteria_sensor) on a fake board.
 * Run: pio test -e native -f test_bench
 */
#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "bl_app.h"
#include "bs_sensor.h"
#include "fake_hw.h"

static char out[65536];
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

static void test_cyano_detected(void)
{
    fake.blue_f8 = 1000;
    fake.amber_f7 = 600;
    send("t");
    clear_output();
    run_ms(3000);
    TEST_ASSERT_EQUAL_INT(1, count("\"state\":\"cyano\""));
}

static void test_blank_then_sample_has_net(void)
{
    send("z");
    run_ms(3000);
    TEST_ASSERT_TRUE(bs_has_blank());
    TEST_ASSERT_EQUAL_INT(1, count("\"kind\":\"blank\""));
    TEST_ASSERT_EQUAL_INT(0, count("\"t\":\"detect\"")); /* no decision on a blank */

    clear_output();
    send("t");
    run_ms(3000);
    TEST_ASSERT_EQUAL_INT(1, count("\"net_blue\""));
    TEST_ASSERT_EQUAL_INT(1, count("\"blank\":true}")); /* end of detect "why" */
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
    RUN_TEST(test_cyano_detected);
    RUN_TEST(test_blank_then_sample_has_net);
    RUN_TEST(test_sensor_missing_at_boot);
    RUN_TEST(test_sensor_timeout_during_sequence);
    return UNITY_END();
}
