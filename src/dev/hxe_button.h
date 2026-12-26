/* hxe_button.h -- a push button from a pin to ground (or to the supply).
 *
 * Pressed, it drives the pin strongly; released, it leaves it alone, so the
 * pin needs a pull-up (or pull-down) like the real one, or it floats. Contacts
 * bounce: each press and release chatters for bounce_time, a few edges at
 * shrinking intervals that are the same every run (the seed fixes them), so
 * debounce code meets what it meets on the bench. bounce_time 0 is a clean
 * switch. */
#ifndef HXE_BUTTON_H
#define HXE_BUTTON_H

#include "core/hxe_net.h"

typedef struct hxe_button {
    const char *name;
    hxe_net    *net;
    hxe_net_drv drv;
    hxe_sched  *sched;
    hxe_event   ev;
    bool        to_supply;      /* pressed drives 1, not 0 */
    bool        pressed;        /* where it's heading */
    bool        closed;         /* the contact right now */
    hxe_time    bounce_time;
    int         left;           /* bounce edges still to come */
    hxe_time    gap;
    uint32_t    seed;
    uint64_t    edges;
} hxe_button;

void hxe_button_init(hxe_button *b, const char *name, hxe_net *net, hxe_sched *s, bool to_supply,
                     hxe_time bounce_time);
void hxe_button_set(hxe_button *b, bool pressed);   /* now; bounces follow */

#endif
