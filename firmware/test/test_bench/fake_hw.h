/* Fake hardware layer state for PC tests. */
#ifndef FAKE_HW_H
#define FAKE_HW_H

#include "bs_hw.h"

typedef struct {
    uint32_t now;            /* value returned by bs_hw_millis() */
    bool     sensor_present; /* false: init fails and readings never finish */
    int      polls_needed;   /* polls until a reading is done */
    int      blue_f8;        /* extra F8 counts while blue is on */
    int      amber_f7;       /* extra F7 counts while amber is on */
    bs_led_t led;            /* last LED write */
    uint8_t  duty;
    int      led_writes;
    uint8_t  gain_index;
} fake_hw_t;

extern fake_hw_t fake;

void fake_hw_reset(void);

#endif
