/*
 * bl_app.c - bench test application (see bl_app.h and docs/PROTOCOL.md).
 */
#include "bl_app.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "bl_json.h"
#include "bl_parse.h"
#include "bs_detect.h"
#include "bs_hw.h"
#include "bs_sensor.h"

#define AS7341_I2C_ADDR 0x39

/* Everything the GUI sees in a state message. Sent again whenever any field changes. */
typedef struct {
    bs_led_t led;
    uint8_t  duty_blue;
    uint8_t  duty_amber;
    bool     cycle;
    bool     stream;
    bool     busy;
    bool     auto_on;
    bool     blank;
    uint8_t  gain_index;
    bool     sensor_ok;
} snapshot_t;

static struct {
    bl_write_fn write;
    bl_parser_t parser;

    bool     cycle;
    uint8_t  cycle_step;
    uint32_t cycle_t;

    bool     stream;
    uint32_t stream_t;

    bool     auto_on;
    uint32_t auto_t;

    bool     pending_single; /* next single reading came from 'r', not the stream */
    uint32_t reading_seq;
    uint32_t test_seq;

    snapshot_t last_sent;
} a;

/* Big buffers are static, not on the stack (ESP8266 has a small stack). */
static bl_json_t j;
static bs_measurement_t meas;

static const bs_led_t CYCLE_SEQUENCE[4] = { BS_LED_BLUE, BS_LED_OFF, BS_LED_AMBER, BS_LED_OFF };
static const char *const PHASE_NAMES[BS_NUM_PHASES] = { "dark1", "blue", "dark2", "amber" };

/* ------------------------------------------------------------------ output helpers */

static void send_json(void)
{
    bl_json_end(&j);
    if (!j.overflow) {
        a.write(j.buf, j.len);
    }
}

/* One line of free text. */
static void text(const char *fmt, ...)
{
    char line[160];
    va_list args;
    int n;
    va_start(args, fmt);
    n = vsnprintf(line, sizeof(line) - 1, fmt, args);
    va_end(args);
    if (n < 0) return;
    if (n > (int)sizeof(line) - 2) n = (int)sizeof(line) - 2;
    line[n++] = '\n';
    a.write(line, (size_t)n);
}

static const char *led_name(bs_led_t led)
{
    if (led == BS_LED_BLUE)  return "blue";
    if (led == BS_LED_AMBER) return "amber";
    return "off";
}

static bool is_busy(void)
{
    return bs_sequence_running() || a.auto_on;
}

static void take_snapshot(snapshot_t *s)
{
    memset(s, 0, sizeof(*s));
    s->led        = bs_get_led();
    s->duty_blue  = bs_get_duty(BS_LED_BLUE);
    s->duty_amber = bs_get_duty(BS_LED_AMBER);
    s->cycle      = a.cycle;
    s->stream     = a.stream;
    s->busy       = is_busy();
    s->auto_on    = a.auto_on;
    s->blank      = bs_has_blank();
    s->gain_index = bs_get_gain_index();
    s->sensor_ok  = bs_sensor_ok();
}

static bool snapshot_equal(const snapshot_t *x, const snapshot_t *y)
{
    return x->led == y->led && x->duty_blue == y->duty_blue && x->duty_amber == y->duty_amber
        && x->cycle == y->cycle && x->stream == y->stream && x->busy == y->busy
        && x->auto_on == y->auto_on && x->blank == y->blank
        && x->gain_index == y->gain_index && x->sensor_ok == y->sensor_ok;
}

/* ------------------------------------------------------------------ messages */

static void send_hello(void)
{
    bl_json_begin(&j, "hello");
    bl_json_str(&j, "fw", BL_FW_NAME);
    bl_json_str(&j, "fw_ver", BL_FW_VER);
    bl_json_int(&j, "proto", BL_PROTO);
    bl_json_str(&j, "board", bs_hw_board_name());
    send_json();
}

static void send_state(void)
{
    snapshot_t s;
    take_snapshot(&s);

    bl_json_begin(&j, "state");
    bl_json_str(&j, "led", led_name(s.led));
    bl_json_obj_begin(&j, "duty");
    bl_json_int(&j, "blue", s.duty_blue);
    bl_json_int(&j, "amber", s.duty_amber);
    bl_json_obj_end(&j);
    bl_json_bool(&j, "cycle", s.cycle);
    bl_json_bool(&j, "stream", s.stream);
    bl_json_int(&j, "stream_ms", BL_STREAM_MS);
    bl_json_bool(&j, "busy", s.busy);
    bl_json_bool(&j, "auto", s.auto_on);
    bl_json_int(&j, "auto_ms", BL_AUTO_MS);
    bl_json_bool(&j, "blank", s.blank);
    bl_json_str(&j, "gain", bs_gain_name(s.gain_index));
    bl_json_int(&j, "atime", bs_get_atime());
    bl_json_int(&j, "astep", bs_get_astep());
    bl_json_int(&j, "fs", bs_get_fs());
    bl_json_bool(&j, "sensor_ok", s.sensor_ok);
    send_json();

    a.last_sent = s;
}

static void send_state_if_changed(void)
{
    snapshot_t s;
    take_snapshot(&s);
    if (!snapshot_equal(&s, &a.last_sent)) {
        send_state();
    }
}

static void send_error(const char *code, const char *msg)
{
    bl_json_begin(&j, "error");
    bl_json_str(&j, "code", code);
    bl_json_str(&j, "msg", msg);
    send_json();
}

static void send_reading(const bs_reading_t *r)
{
    const char *src;
    if (r->from_sequence) {
        src = "test";
    } else if (a.pending_single) {
        src = "single";
        a.pending_single = false;
    } else {
        src = "stream";
    }

    a.reading_seq++;
    bl_json_begin(&j, "reading");
    bl_json_int(&j, "seq", (long)a.reading_seq);
    bl_json_int(&j, "ms", (long)r->ms);
    bl_json_str(&j, "src", src);
    if (r->from_sequence) {
        bl_json_str(&j, "phase", PHASE_NAMES[r->phase]);
    }
    bl_json_str(&j, "led", led_name(r->led));
    bl_json_int(&j, "duty", r->duty);
    bl_json_str(&j, "gain", bs_gain_name(r->gain_index));
    bl_json_int(&j, "fs", r->fs);
    bl_json_u8_array(&j, "sat", r->sat, BS_NUM_CH);
    bl_json_u16_array(&j, "ch", r->ch, BS_NUM_CH);
    send_json();
}

static void send_test(const bs_measurement_t *m)
{
    bl_json_begin(&j, "test");
    bl_json_int(&j, "seq", (long)a.test_seq);
    bl_json_int(&j, "ms", (long)m->ms);
    bl_json_str(&j, "kind", m->kind == BS_SEQ_BLANK ? "blank" : "sample");
    bl_json_str(&j, "gain", bs_gain_name(m->gain_index));
    bl_json_int(&j, "fs", m->fs);
    bl_json_obj_begin(&j, "duty");
    bl_json_int(&j, "blue", m->duty_blue);
    bl_json_int(&j, "amber", m->duty_amber);
    bl_json_obj_end(&j);
    bl_json_int(&j, "n", m->n);
    bl_json_bool(&j, "sat", m->sat);
    bl_json_u16_array(&j, "dark1", m->raw[BS_PHASE_DARK1], BS_NUM_CH);
    bl_json_u16_array(&j, "blue",  m->raw[BS_PHASE_BLUE],  BS_NUM_CH);
    bl_json_u16_array(&j, "dark2", m->raw[BS_PHASE_DARK2], BS_NUM_CH);
    bl_json_u16_array(&j, "amber", m->raw[BS_PHASE_AMBER], BS_NUM_CH);
    bl_json_i32_array(&j, "diff_blue",  m->diff_blue,  BS_NUM_CH);
    bl_json_i32_array(&j, "diff_amber", m->diff_amber, BS_NUM_CH);
    if (m->has_net) {
        bl_json_i32_array(&j, "net_blue",  m->net_blue,  BS_NUM_CH);
        bl_json_i32_array(&j, "net_amber", m->net_amber, BS_NUM_CH);
    }
    send_json();
}

static void send_detect(const bs_detection_t *d)
{
    const bs_detect_cfg_t *cfg = &bs_get_config()->detect;

    bl_json_begin(&j, "detect");
    bl_json_int(&j, "test_seq", (long)a.test_seq);
    bl_json_str(&j, "state", bs_det_state_name(d->state));
    bl_json_str(&j, "label", bs_det_state_label(d->state));
    bl_json_obj_begin(&j, "why");
    bl_json_int(&j, "chl", (long)d->chl);
    bl_json_int(&j, "pc", (long)d->pc);
    bl_json_int(&j, "ratio_pct", (long)d->ratio_pct);
    bl_json_int(&j, "chl_min", (long)cfg->chl_min);
    bl_json_int(&j, "pc_min", (long)cfg->pc_min);
    bl_json_int(&j, "ratio_min_pct", (long)cfg->ratio_min_pct);
    bl_json_bool(&j, "blank", d->used_blank);
    if (d->reason != BS_REASON_NONE) {
        bl_json_str(&j, "reason", bs_det_reason_name(d->reason));
    }
    bl_json_obj_end(&j);
    send_json();
}

static void print_help(void)
{
    text("");
    text("Bacteria sensor bench firmware %s (protocol %d, see docs/PROTOCOL.md)", BL_FW_VER, BL_PROTO);
    text("LEDs:   b blue, a amber, o off, c cycle, + / - duty of lit bank, pb<0-100> / pa<0-100>");
    text("Sensor: r read once, m stream on/off, g / G gain down / up, s I2C scan");
    text("Test:   t test sequence, T auto test on/off, x abort, z store blank (clean water), Z clear blank");
    text("Other:  ? help, v hello");
}

/* ------------------------------------------------------------------ actions */

static void i2c_scan(void)
{
    int found = 0;
    uint8_t addr;
    text("Scanning I2C...");
    for (addr = 1; addr < 127; addr++) {
        if (bs_hw_i2c_probe(addr)) {
            text("  Device at 0x%02X%s", addr, addr == AS7341_I2C_ADDR ? " (AS7341)" : "");
            found++;
        }
    }
    if (found == 0) {
        text("  No devices found. Check power, SDA/SCL and GND.");
    }
    if (!bs_sensor_ok()) {
        if (bs_retry_sensor() == BS_OK) {
            text("AS7341 found and initialised.");
        } else {
            text("AS7341 still not found.");
        }
    }
}

static void cycle_step_now(uint32_t now)
{
    bs_set_led(CYCLE_SEQUENCE[a.cycle_step]);
    a.cycle_step = (uint8_t)((a.cycle_step + 1) % 4);
    a.cycle_t = now;
}

static void report_result(bs_result_t r)
{
    switch (r) {
    case BS_ERR_BUSY:           send_error("busy", "sequence running"); break;
    case BS_ERR_SENSOR_MISSING: send_error("sensor_missing", "AS7341 not available, try s"); break;
    case BS_ERR_SENSOR_TIMEOUT: send_error("sensor_timeout", "AS7341 did not answer"); break;
    case BS_ERR_BAD_ARGUMENT:   send_error("bad_argument", ""); break;
    default: break;
    }
}

static void start_sequence(bs_seq_kind_t kind)
{
    bs_result_t r;
    a.stream = false;
    a.cycle  = false;
    r = bs_start_sequence(kind);
    if (r != BS_OK) {
        report_result(r);
    }
    send_state();
}

/* Commands allowed while busy (docs/PROTOCOL.md section 3.5). */
static bool allowed_while_busy(char letter)
{
    return letter == '?' || letter == 'v' || letter == 'x' || letter == 'T';
}

static void handle_command(const bl_cmd_t *c, uint32_t now)
{
    bs_result_t r;
    char letter;

    if (c->kind == BL_CMD_ERROR) {
        if (c->error == BL_PERR_TOO_LONG)          send_error("line_too_long", c->text);
        else if (c->error == BL_PERR_BAD_ARGUMENT) send_error("bad_argument", c->text);
        else                                        send_error("unknown_command", c->text);
        return;
    }

    letter = (c->kind == BL_CMD_LETTER) ? c->letter : 'p';
    if (is_busy() && !allowed_while_busy(letter)) {
        send_error("busy", c->text);
        return;
    }

    if (c->kind == BL_CMD_SET_DUTY) {
        r = bs_set_duty(c->bank == 'b' ? BS_LED_BLUE : BS_LED_AMBER, c->value);
        if (r != BS_OK) report_result(r);
        else send_state();
        return;
    }

    switch (letter) {
    case 'b': a.cycle = false; bs_set_led(BS_LED_BLUE);  send_state(); break;
    case 'a': a.cycle = false; bs_set_led(BS_LED_AMBER); send_state(); break;
    case 'o': a.cycle = false; bs_set_led(BS_LED_OFF);   send_state(); break;

    case 'c':
        a.cycle = !a.cycle;
        if (a.cycle) {
            a.cycle_step = 0;
            cycle_step_now(now);
        } else {
            bs_set_led(BS_LED_OFF);
        }
        send_state();
        break;

    case '+':
    case '-': {
        bs_led_t led = bs_get_led();
        int pct;
        if (led == BS_LED_OFF) {
            send_error("no_active_bank", c->text);
            break;
        }
        pct = bs_get_duty(led) + (letter == '+' ? 10 : -10);
        if (pct > 100) pct = 100;
        if (pct < 0) pct = 0;
        bs_set_duty(led, pct);
        send_state();
        break;
    }

    case 'r':
        r = bs_request_reading();
        if (r != BS_OK) report_result(r);
        else a.pending_single = true;
        break;

    case 'm':
        if (!a.stream && !bs_sensor_ok()) {
            report_result(BS_ERR_SENSOR_MISSING);
            break;
        }
        a.stream = !a.stream;
        a.stream_t = now - BL_STREAM_MS; /* first reading at once */
        send_state();
        break;

    case 'g':
    case 'G':
        r = bs_set_gain_index(bs_get_gain_index() + (letter == 'G' ? 1 : -1));
        if (r != BS_OK) report_result(r);
        send_state();
        break;

    case 's':
        i2c_scan();
        send_state();
        break;

    case 't': start_sequence(BS_SEQ_SAMPLE); break;
    case 'z': start_sequence(BS_SEQ_BLANK);  break;

    case 'T':
        if (a.auto_on) {
            a.auto_on = false; /* a running sequence still finishes */
        } else if (!bs_sensor_ok()) {
            report_result(BS_ERR_SENSOR_MISSING);
            break;
        } else {
            a.auto_on = true;
            a.stream  = false;
            a.cycle   = false;
            a.auto_t  = now - BL_AUTO_MS; /* first sequence at once */
        }
        send_state();
        break;

    case 'x':
        bs_abort();
        a.auto_on = false;
        a.pending_single = false;
        send_state();
        break;

    case 'Z':
        bs_clear_blank();
        send_state();
        break;

    case '?':
        print_help();
        send_state();
        break;

    case 'v':
        send_hello();
        send_state();
        break;

    default:
        send_error("unknown_command", c->text);
        break;
    }
}

/* ------------------------------------------------------------------ public */

void bl_app_init(bl_write_fn write, const bs_config_t *cfg)
{
    memset(&a, 0, sizeof(a));
    a.write = write;
    bl_parser_init(&a.parser);

    /* Empty line first: ends any boot noise line, so hello starts on a fresh line. */
    text("");
    text("Bacteria sensor bench firmware %s. Type ? for help.", BL_FW_VER);
    if (!bs_init(cfg)) {
        text("AS7341 not found. Check wiring, then type s to scan and retry.");
    }
    send_hello();
    send_state();
}

void bl_app_feed(char c)
{
    bl_cmd_t cmd;
    if (bl_parser_feed(&a.parser, c, &cmd)) {
        handle_command(&cmd, bs_hw_millis());
    }
}

void bl_app_update(uint32_t now_ms)
{
    bs_reading_t r;
    bs_detection_t d;
    bs_result_t err;

    bs_update(now_ms);

    if (bs_take_reading(&r)) {
        send_reading(&r);
    }

    if (bs_take_result(&meas, &d)) {
        a.test_seq++;
        send_test(&meas);
        if (meas.kind == BS_SEQ_SAMPLE) {
            send_detect(&d);
        }
    }

    err = bs_take_error();
    if (err != BS_OK) {
        report_result(err);
        a.stream = false;
        a.auto_on = false;
        a.pending_single = false;
    }

    if (a.cycle && (uint32_t)(now_ms - a.cycle_t) >= BL_CYCLE_STEP_MS) {
        cycle_step_now(now_ms);
    }

    if (a.stream && !bs_reading_pending() && !bs_sequence_running()
        && (uint32_t)(now_ms - a.stream_t) >= BL_STREAM_MS) {
        a.stream_t = now_ms;
        if (bs_request_reading() != BS_OK) {
            a.stream = false;
            report_result(BS_ERR_SENSOR_MISSING);
        }
    }

    if (a.auto_on && !bs_sequence_running() && (uint32_t)(now_ms - a.auto_t) >= BL_AUTO_MS) {
        a.auto_t = now_ms;
        bs_result_t res = bs_start_sequence(BS_SEQ_SAMPLE);
        if (res != BS_OK) {
            a.auto_on = false;
            report_result(res);
        }
    }

    send_state_if_changed();
}
