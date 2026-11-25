/* Fake bs_hw.h for PC tests: a simulated AS7341 and LED banks. */
#include "fake_hw.h"

#include <string.h>

fake_hw_t fake;

static bool reading;
static int polls;

void fake_hw_reset(void)
{
    memset(&fake, 0, sizeof(fake));
    fake.now = 1000;
    fake.sensor_present = true;
    fake.polls_needed = 3;
    reading = false;
    polls = 0;
}

void bs_hw_led_write(bs_led_t led, uint8_t duty_pct)
{
    fake.led = led;
    fake.duty = duty_pct;
    fake.led_writes++;
}

bool bs_hw_sensor_init(uint8_t atime, uint16_t astep, uint8_t gain_index)
{
    (void)atime;
    (void)astep;
    (void)gain_index;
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
    return fake.sensor_present;
}

int bs_hw_sensor_poll(uint16_t ch[BS_NUM_CH])
{
    int i;
    if (!reading || !fake.sensor_present) return 0; /* a dead sensor never finishes */
    if (++polls < fake.polls_needed) return 0;
    reading = false;

    for (i = 0; i < BS_NUM_CH; i++) ch[i] = 100; /* dark level */
    if (fake.led == BS_LED_BLUE) {
        ch[BS_CH_F3] = 5000; /* excitation leakage */
        ch[BS_CH_F8] = (uint16_t)(100 + fake.blue_f8);
    } else if (fake.led == BS_LED_AMBER) {
        ch[BS_CH_F6] = 5000;
        ch[BS_CH_F7] = (uint16_t)(100 + fake.amber_f7);
    }
    return 1;
}

uint32_t bs_hw_millis(void) { return fake.now; }

bool bs_hw_i2c_probe(uint8_t addr) { return fake.sensor_present && addr == 0x39; }

const char *bs_hw_board_name(void) { return "fake"; }
