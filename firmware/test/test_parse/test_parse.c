/* Unit tests for lib/bench_link/bl_parse.c. Run: pio test -e native -f test_parse */
#include <string.h>
#include <unity.h>

#include "bl_parse.h"

static bl_parser_t p;
static bl_cmd_t cmds[8];
static int ncmd;

void setUp(void)
{
    bl_parser_init(&p);
    ncmd = 0;
}

void tearDown(void) {}

static void feed(const char *s)
{
    for (; *s != '\0'; s++) {
        bl_cmd_t c;
        if (bl_parser_feed(&p, *s, &c) && ncmd < 8) {
            cmds[ncmd++] = c;
        }
    }
}

static void test_letter_runs_without_newline(void)
{
    feed("b");
    TEST_ASSERT_EQUAL_INT(1, ncmd);
    TEST_ASSERT_EQUAL(BL_CMD_LETTER, cmds[0].kind);
    TEST_ASSERT_EQUAL_CHAR('b', cmds[0].letter);
}

static void test_letter_then_newline_gives_one_command(void)
{
    feed("b\r\n");
    TEST_ASSERT_EQUAL_INT(1, ncmd);
}

static void test_letters_typed_in_a_row(void)
{
    feed("bm");
    TEST_ASSERT_EQUAL_INT(2, ncmd);
    TEST_ASSERT_EQUAL_CHAR('m', cmds[1].letter);
}

static void test_leading_space_skipped(void)
{
    feed(" a");
    TEST_ASSERT_EQUAL_INT(1, ncmd);
    TEST_ASSERT_EQUAL_CHAR('a', cmds[0].letter);
}

static void test_set_duty(void)
{
    feed("pb60\n");
    TEST_ASSERT_EQUAL_INT(1, ncmd);
    TEST_ASSERT_EQUAL(BL_CMD_SET_DUTY, cmds[0].kind);
    TEST_ASSERT_EQUAL_CHAR('b', cmds[0].bank);
    TEST_ASSERT_EQUAL_INT(60, cmds[0].value);

    feed("pa0\n");
    TEST_ASSERT_EQUAL_INT(2, ncmd);
    TEST_ASSERT_EQUAL_CHAR('a', cmds[1].bank);
    TEST_ASSERT_EQUAL_INT(0, cmds[1].value);
}

static void test_set_duty_out_of_range(void)
{
    feed("pb150\n");
    TEST_ASSERT_EQUAL_INT(1, ncmd);
    TEST_ASSERT_EQUAL(BL_CMD_ERROR, cmds[0].kind);
    TEST_ASSERT_EQUAL(BL_PERR_BAD_ARGUMENT, cmds[0].error);
    TEST_ASSERT_EQUAL_STRING("pb150", cmds[0].text);
}

static void test_set_duty_missing_value(void)
{
    feed("pa\n");
    TEST_ASSERT_EQUAL(BL_PERR_BAD_ARGUMENT, cmds[0].error);
}

static void test_unknown(void)
{
    feed("hello\n");
    TEST_ASSERT_EQUAL_INT(1, ncmd);
    TEST_ASSERT_EQUAL(BL_PERR_UNKNOWN, cmds[0].error);
    TEST_ASSERT_EQUAL_STRING("hello", cmds[0].text);
}

static void test_too_long(void)
{
    feed("qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq\n"); /* 44 chars */
    TEST_ASSERT_EQUAL_INT(1, ncmd);
    TEST_ASSERT_EQUAL(BL_PERR_TOO_LONG, cmds[0].error);
    feed("b"); /* parser is usable again */
    TEST_ASSERT_EQUAL_INT(2, ncmd);
    TEST_ASSERT_EQUAL(BL_CMD_LETTER, cmds[1].kind);
}

static void test_empty_lines_ignored(void)
{
    feed("\n\r\n\n");
    TEST_ASSERT_EQUAL_INT(0, ncmd);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_letter_runs_without_newline);
    RUN_TEST(test_letter_then_newline_gives_one_command);
    RUN_TEST(test_letters_typed_in_a_row);
    RUN_TEST(test_leading_space_skipped);
    RUN_TEST(test_set_duty);
    RUN_TEST(test_set_duty_out_of_range);
    RUN_TEST(test_set_duty_missing_value);
    RUN_TEST(test_unknown);
    RUN_TEST(test_too_long);
    RUN_TEST(test_empty_lines_ignored);
    return UNITY_END();
}
