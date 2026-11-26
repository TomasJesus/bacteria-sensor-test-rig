/* Fake hardware layer state for PC tests. */
#ifndef FAKE_HW_H
#define FAKE_HW_H

#include "bs_hw.h"

typedef struct {
    uint32_t now;            /* value returned by bs_hw_millis() */
    bool     sensor_present; /* false: init fails and readings never finish */
    int      polls_needed;   /* polls until a reading is done */
    int      blue_f8;        /* extra F8 counts while blue is on (at 64x and 100 % duty) */
    int      amber_f7;       /* extra F7 counts while amber is on (at 64x and 100 % duty) */
    int      amber_f8;       /* extra F8 counts while amber is on (at 64x and 100 % duty) */
    int      refl_pct;       /* reflection of the sample in percent of clean water (100) */
    int      wobble_pct;     /* moving water: reflected light +/- this % on alternate readings */
    bs_led_t led;            /* last LED write */
    uint8_t  duty;
    int      led_writes;
    uint8_t  gain_index;
    int      ambient;        /* extra Clear counts at all times (light getting into the box) */
    int      jitter;         /* F7/F8 under light: +jitter on even sequences, -jitter on odd */
    int      ramp;           /* extra F8 under blue per reading since the LED went on */
    bool     store_ok;       /* false: the non-volatile store fails */
    int      store_saves;    /* number of bs_hw_store_save() calls */
} fake_hw_t;

extern fake_hw_t fake;

/* Resets everything, including the fake flash store. */
void fake_hw_reset(void);

#endif
