/* Fake bs_hw.h for PC tests: a simulated AS7341 and LED banks. */
#include "fake_hw.h"

#include <string.h>

fake_hw_t fake;

static bool reading;
static int polls;
static int starts;                          /* readings started: 16 per test sequence */
static int since_led;                       /* readings finished since the last LED write */
static uint8_t store[BS_HW_STORE_MAX];      /* fake flash: survives boot(), not fake_hw_reset() */

void fake_hw_reset(void)
{
    memset(&fake, 0, sizeof(fake));
    fake.now = 1000;
    fake.sensor_present = true;
    fake.polls_needed = 3;
    fake.store_ok = true;
    fake.refl_pct = 100;
    reading = false;
    polls = 0;
    starts = 0;
    since_led = 0;
    memset(store, 0xFF, sizeof(store)); /* erased flash reads as 0xFF */
}

void bs_hw_begin(void)
{
    fake.led = BS_LED_OFF;
}

/* Blocking helpers wait with this: let fake time pass. */
void bs_hw_yield(void)
{
    fake.now++;
}

void bs_hw_led_write(bs_led_t led, uint8_t duty_pct)
{
    fake.led = led;
    fake.duty = duty_pct;
    fake.led_writes++;
    since_led = 0;
}

bool bs_hw_sensor_init(uint8_t atime, uint16_t astep, uint8_t gain_index)
{
    (void)atime;
    (void)astep;
    fake.gain_index = gain_index;
    return fake.sensor_present;
}

bool bs_hw_sensor_set_gain(uint8_t gain_index)
{
    fake.gain_index = gain_index;
    return fake.sensor_present;
}

bool bs_hw_sensor_start(void)
{
    reading = true;
    polls = 0;
    starts++;
    return fake.sensor_present;
}

/* Dark level plus light that scales with duty and gain (64x = 1, x2 per gain step),
   clamped at full scale (18000 for ATIME 29 / ASTEP 599) like the real sensor. */
static uint16_t lit(long counts_64x_full)
{
    long v = counts_64x_full * fake.duty / 100;
    if (fake.gain_index >= 7) v <<= (fake.gain_index - 7);
    else                      v >>= (7 - fake.gain_index);
    v += 100;
    if (v > 18000) v = 18000;
    if (v < 0) v = 0;
    return (uint16_t)v;
}

int bs_hw_sensor_poll(uint16_t ch[BS_NUM_CH])
{
    int i;
    long refl;
    if (!reading || !fake.sensor_present) return 0; /* a dead sensor never finishes */
    if (++polls < fake.polls_needed) return 0;
    reading = false;

    /* Same jitter for all 16 readings of one sequence, so averaging does not remove it. */
    int j = (((starts - 1) / 16) % 2 == 0) ? fake.jitter : -fake.jitter;

    for (i = 0; i < BS_NUM_CH; i++) ch[i] = 100; /* dark level */
    ch[BS_CH_CLEAR] = (uint16_t)(100 + fake.ambient);
    /* Reflected LED light scales with refl_pct in every channel (also its leak into F7 / F8);
       fluorescence (blue_f8, amber_f7, amber_f8) does not. */
    refl = fake.refl_pct + ((since_led % 2 == 0) ? fake.wobble_pct : -fake.wobble_pct);
    if (fake.led == BS_LED_BLUE) {
        ch[BS_CH_F3] = lit(5000L * refl / 100);                 /* reflected blue */
        ch[BS_CH_F8] = lit(1000L * refl / 100 + fake.blue_f8);  /* leak + chlorophyll */
        ch[BS_CH_F8] = (uint16_t)(ch[BS_CH_F8] + j + fake.ramp * since_led);
    } else if (fake.led == BS_LED_AMBER) {
        ch[BS_CH_F6] = lit(5000L * refl / 100);
        ch[BS_CH_F7] = lit(1000L * refl / 100 + fake.amber_f7);
        ch[BS_CH_F7] = (uint16_t)(ch[BS_CH_F7] + j);
        ch[BS_CH_F8] = lit(300L * refl / 100 + fake.amber_f8);
    }
    since_led++;
    return 1;
}

uint32_t bs_hw_millis(void) { return fake.now; }

bool bs_hw_i2c_probe(uint8_t addr) { return fake.sensor_present && addr == 0x39; }

const char *bs_hw_board_name(void) { return "fake"; }

bool bs_hw_store_load(void *data, uint16_t len)
{
    if (!fake.store_ok || len > sizeof(store)) return false;
    memcpy(data, store, len);
    return true;
}

bool bs_hw_store_save(const void *data, uint16_t len)
{
    fake.store_saves++;
    if (!fake.store_ok || len > sizeof(store)) return false;
    memcpy(store, data, len);
    return true;
}
