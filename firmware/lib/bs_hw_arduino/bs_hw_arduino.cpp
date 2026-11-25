/*
 * bs_hw_arduino.cpp - bs_hw.h for Arduino boards: PWM LED banks + Adafruit AS7341 driver.
 *
 * This is the only file that calls Arduino, Wire or the sensor library. Moving to another
 * board means changing board_pins.h and, if needed, the PWM calls below.
 */
#include "bs_hw_arduino.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <Wire.h>
#include <Adafruit_AS7341.h>

#if defined(ESP8266)
#include <ESP8266WiFi.h>
#endif

#include "board_pins.h"

static Adafruit_AS7341 as7341;
static bool fs_ok = false;  /* flash filesystem mounted */

#define CAL_FILE "/cal.bin"

/* The library reads 12 values (two halves, each with its own Clear and NIR).
   These are the 10 we use, in BS_NUM_CH order: F1..F8, Clear, NIR (second half). */
static const uint8_t LIB_INDEX[BS_NUM_CH] = {
    AS7341_CHANNEL_415nm_F1, AS7341_CHANNEL_445nm_F2, AS7341_CHANNEL_480nm_F3,
    AS7341_CHANNEL_515nm_F4, AS7341_CHANNEL_555nm_F5, AS7341_CHANNEL_590nm_F6,
    AS7341_CHANNEL_630nm_F7, AS7341_CHANNEL_680nm_F8, AS7341_CHANNEL_CLEAR,
    AS7341_CHANNEL_NIR
};

static const as7341_gain_t GAINS[BS_NUM_GAINS] = {
    AS7341_GAIN_0_5X, AS7341_GAIN_1X,   AS7341_GAIN_2X,   AS7341_GAIN_4X,
    AS7341_GAIN_8X,   AS7341_GAIN_16X,  AS7341_GAIN_32X,  AS7341_GAIN_64X,
    AS7341_GAIN_128X, AS7341_GAIN_256X, AS7341_GAIN_512X
};

void bs_hw_arduino_begin(void)
{
    /* Outputs low first so neither bank flashes on at boot. */
    pinMode(PIN_LED_BLUE, OUTPUT);
    pinMode(PIN_LED_AMBER, OUTPUT);
    digitalWrite(PIN_LED_BLUE, LOW);
    digitalWrite(PIN_LED_AMBER, LOW);

#if defined(ESP8266)
    analogWriteRange(PWM_RANGE);  /* ESP8266 core: PWM resolution 0..PWM_RANGE */
    analogWriteFreq(PWM_FREQ_HZ);
    WiFi.mode(WIFI_OFF);          /* radio not needed on the bench */
#endif

    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);

    /* Flash filesystem for the calibration file. ESP8266: begin() formats an empty or broken
       filesystem by itself (the very first boot takes a few seconds). ESP32: begin(true). */
#if defined(ESP8266)
    fs_ok = LittleFS.begin();
#else
    fs_ok = LittleFS.begin(true);
#endif
}

void bs_hw_led_write(bs_led_t led, uint8_t duty_pct)
{
    uint32_t duty;
    if (duty_pct > 100) duty_pct = 100;
    duty = (uint32_t)duty_pct * PWM_RANGE / 100;

    /* Turn the other bank off first, so both are never on together. */
    if (led == BS_LED_BLUE) {
        analogWrite(PIN_LED_AMBER, 0);
        analogWrite(PIN_LED_BLUE, duty);
    } else if (led == BS_LED_AMBER) {
        analogWrite(PIN_LED_BLUE, 0);
        analogWrite(PIN_LED_AMBER, duty);
    } else {
        analogWrite(PIN_LED_BLUE, 0);
        analogWrite(PIN_LED_AMBER, 0);
    }
}

bool bs_hw_sensor_init(uint8_t atime, uint16_t astep, uint8_t gain_index)
{
    if (gain_index >= BS_NUM_GAINS) gain_index = BS_NUM_GAINS - 1;
    if (!as7341.begin()) return false;
    as7341.setATIME(atime);
    as7341.setASTEP(astep);
    as7341.setGain(GAINS[gain_index]);
    as7341.enableLED(false);  /* keep the breakout's own white LED off */
    return true;
}

bool bs_hw_sensor_set_gain(uint8_t gain_index)
{
    if (gain_index >= BS_NUM_GAINS) return false;
    return as7341.setGain(GAINS[gain_index]);
}

bool bs_hw_sensor_start(void)
{
    /* Non-blocking: the library steps through both halves in checkReadingProgress(). */
    return as7341.startReading();
}

int bs_hw_sensor_poll(uint16_t ch[BS_NUM_CH])
{
    uint16_t all[12];
    /* checkReadingProgress() has no timeout of its own; bs_sensor.c handles that.
       It busy-waits a few ms when it switches halves (SMUX), which is acceptable. */
    if (!as7341.checkReadingProgress()) return 0;
    as7341.getAllChannels(all);
    for (int i = 0; i < BS_NUM_CH; i++) {
        ch[i] = all[LIB_INDEX[i]];
    }
    return 1;
}

uint32_t bs_hw_millis(void)
{
    return millis();
}

bool bs_hw_i2c_probe(uint8_t addr)
{
    Wire.beginTransmission(addr);
    return Wire.endTransmission() == 0;
}

const char *bs_hw_board_name(void)
{
    return BOARD_NAME;
}

bool bs_hw_store_load(void *data, uint16_t len)
{
    if (!fs_ok || len > BS_HW_STORE_MAX) return false;
    File f = LittleFS.open(CAL_FILE, "r");
    if (!f) return false;
    size_t got = f.read(static_cast<uint8_t *>(data), len);
    f.close();
    return got == len;
}

bool bs_hw_store_save(const void *data, uint16_t len)
{
    if (!fs_ok || len > BS_HW_STORE_MAX) return false;
    File f = LittleFS.open(CAL_FILE, "w");  /* "w" replaces the old file */
    if (!f) return false;
    size_t put = f.write(static_cast<const uint8_t *>(data), len);
    f.close();
    return put == len;
}
