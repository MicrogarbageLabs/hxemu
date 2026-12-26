/* hxe_led.h -- an LED on a pin, through its resistor to ground (lit by a
 * high) or to the supply (lit by a low).
 *
 * It doesn't drive the pin. It's lit while the pin is driven to its lit
 * level, and dim while only a pull-up gets it there (the classic forgotten
 * pinMode(OUTPUT): the internal pull-up's ~50 kOhm lights it faintly). Its
 * brightness over a stretch of time is the fraction of it spent lit, so PWM
 * dims it as it does the real one; a window reads that each frame. */
#ifndef HXE_LED_H
#define HXE_LED_H

#include "core/hxe_net.h"

typedef enum { HXE_LED_OFF, HXE_LED_DIM, HXE_LED_ON } hxe_led_state;

typedef struct hxe_led {
    const char      *name;
    hxe_net         *net;
    hxe_net_listener lis;
    bool             active_low;     /* to the supply: lit by a low */
    hxe_led_state    state;
    hxe_time         since;          /* when state last changed */
    hxe_time         lit, from;      /* lit time accumulated since from (hxe_led_take) */
    uint64_t         changes;
    void           (*on_change)(void *ctx, struct hxe_led *l, hxe_time t);
    void            *on_change_ctx;
} hxe_led;

void          hxe_led_init(hxe_led *l, const char *name, hxe_net *net, bool active_low);
hxe_led_state hxe_led_get(const hxe_led *l);
/* the fraction of time lit (dim counts a twentieth) since the last call, or
 * since init; and starts the next stretch */
double        hxe_led_take(hxe_led *l, hxe_time now);

#endif
