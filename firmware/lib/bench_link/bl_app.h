/*
 * bl_app.h - bench test application: serial protocol on top of the bacteria sensor module.
 *
 * BENCH ONLY. Plain C. Implements docs/PROTOCOL.md: commands, busy rules, LED cycle,
 * streaming, automatic test sequences and all JSON messages. Not used on the boat.
 *
 * src/main.cpp only moves bytes: Serial -> bl_app_feed(), bl_app output -> Serial.
 */
#ifndef BL_APP_H
#define BL_APP_H

#include <stddef.h>
#include <stdint.h>

#include "bs_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BL_FW_NAME  "sensor-test"
#define BL_FW_VER   "0.4.0"
#define BL_PROTO    3

#define BL_CYCLE_STEP_MS 2000 /* LED cycle: time per step */
#define BL_STREAM_MS     200  /* stream: time between readings (about 5 Hz) */
#define BL_AUTO_MS       5000 /* auto test: time from one sequence start to the next */
#define BL_DUMP_MS       25   /* 'k': time between calpt lines, so other messages get through */

/* Writes one complete line (data ends with '\n'). Must send all bytes. */
typedef void (*bl_write_fn)(const char *data, size_t len);

/* Starts the sensor module with cfg, then prints the boot text, hello and state. */
void bl_app_init(bl_write_fn write, const bs_config_t *cfg);

/* One received character. */
void bl_app_feed(char c);

/* Call every loop(). */
void bl_app_update(uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* BL_APP_H */
