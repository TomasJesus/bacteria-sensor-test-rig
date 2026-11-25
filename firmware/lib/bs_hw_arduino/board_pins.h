/*
 * board_pins.h - pin assignments per board. The only place with pin numbers.
 */
#ifndef BOARD_PINS_H
#define BOARD_PINS_H

#include <Arduino.h>

#if defined(ESP8266)
/* Wemos D1 mini clone (ESP-12F, CH340). Dx names come from the board variant. */
#define BOARD_NAME     "d1_mini"
#define PIN_LED_BLUE   D5   /* blue bank, high-side BD139 + BC638, HIGH = on */
#define PIN_LED_AMBER  D6   /* amber bank, same driver */
#define PIN_I2C_SDA    D2   /* AS7341 */
#define PIN_I2C_SCL    D1
#define PWM_RANGE      1023 /* analogWrite() range set in bs_hw_arduino_begin() */
#define PWM_FREQ_HZ    1000 /* 1 kHz suits the PNP high-side driver */

#else
/* Nano ESP32 / custom PCB: pins not decided yet. On ESP32 the PWM calls also differ
   (analogWriteResolution / analogWriteFrequency instead of analogWriteRange / Freq). */
#error "board_pins.h: no pin assignment for this board yet"
#endif

#endif /* BOARD_PINS_H */
