/*
 * bs_hw.h - what the bacteria sensor module needs from the board.
 *
 * PORTABLE interface. The Arduino implementation is bs_hw_arduino.cpp (pins and options come
 * from the settings section of ../BacteriaSensor.h). Unit tests implement it with a fake.
 * Nothing else in this folder touches hardware.
 */
#ifndef BS_HW_H
#define BS_HW_H

#include "bs_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Prepare the board once, before bs_init(): LED pins low (so no bank flashes at boot), PWM,
   I2C, flash store. */
void bs_hw_begin(void);

/* Let the board do its background work for about 1 ms (used by blocking helpers only). */
void bs_hw_yield(void);

/* Turn one bank on at duty_pct (0..100) and the other bank off. BS_LED_OFF turns both off. */
void bs_hw_led_write(bs_led_t led, uint8_t duty_pct);

/* Start the AS7341 with these settings. Returns false if it does not answer. */
bool bs_hw_sensor_init(uint8_t atime, uint16_t astep, uint8_t gain_index);

/* Set the gain (index 0..10 = 0.5x .. 512x). Returns false on I2C failure. */
bool bs_hw_sensor_set_gain(uint8_t gain_index);

/* Start reading all channels. Returns false on I2C failure. */
bool bs_hw_sensor_start(void);

/*
 * Check the reading started with bs_hw_sensor_start(). Must not block for long.
 * Returns 0 while busy, 1 when done (ch[] filled in BS_NUM_CH order), negative on error.
 * The module handles timeouts itself.
 */
int bs_hw_sensor_poll(uint16_t ch[BS_NUM_CH]);

/* Milliseconds since boot (wraps after ~49 days; the module uses wrap-safe subtraction). */
uint32_t bs_hw_millis(void);

/* True if a device answers at this 7-bit I2C address. Used for diagnostics (I2C scan). */
bool bs_hw_i2c_probe(uint8_t addr);

/* Short board identifier, e.g. "d1_mini". */
const char *bs_hw_board_name(void);

/*
 * Non-volatile store (a file in flash) for the calibration. One record of up to
 * BS_HW_STORE_MAX bytes. The module adds its own check value, so load may return garbage
 * when nothing was ever saved. Both return false if the board has no store or it failed.
 * Saving may block for a few hundred ms (flash writes); it only happens after a calibration.
 */
#define BS_HW_STORE_MAX 16384
bool bs_hw_store_load(void *data, uint16_t len);
bool bs_hw_store_save(const void *data, uint16_t len);

#ifdef __cplusplus
}
#endif

#endif /* BS_HW_H */
