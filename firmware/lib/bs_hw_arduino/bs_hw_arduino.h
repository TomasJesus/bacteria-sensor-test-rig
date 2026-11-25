/*
 * bs_hw_arduino.h - hardware layer for Arduino boards (implements bs_hw.h).
 *
 * Call bs_hw_arduino_begin() first thing in setup(), before bs_init().
 */
#ifndef BS_HW_ARDUINO_H
#define BS_HW_ARDUINO_H

#include "bs_hw.h"

#ifdef __cplusplus
extern "C" {
#endif

/* LED pins low (so no bank flashes at boot), PWM setup, Wi-Fi off, I2C start, flash store. */
void bs_hw_arduino_begin(void);

#ifdef __cplusplus
}
#endif

#endif /* BS_HW_ARDUINO_H */
