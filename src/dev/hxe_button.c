/* hxe_button.c */
#include "hxe_button.h"

static void contact(hxe_button *b, bool closed) {
    if (closed == b->closed) return;
    b->closed = closed;
    b->edges++;
    hxe_net_drive(&b->drv, closed ? (b->to_supply ? HXE_DRIVE_1 : HXE_DRIVE_0) : HXE_DRIVE_Z);
}

static uint32_t next_rand(hxe_button *b) {
    b->seed = b->seed * 1103515245u + 12345u;
    return b->seed >> 16;
}

static void on_bounce(void *ctx, hxe_time when) {
    hxe_button *b = ctx;
    if (b->left <= 0) { contact(b, b->pressed); return; }
    contact(b, !b->closed);
    b->left--;
    hxe_time gap = b->gap / 2 + b->gap * (next_rand(b) % 64) / 128;   /* 50 % to 100 % of the last */
    if (!gap) gap = 1;
    b->gap = gap;
    hxe_sched_at(b->sched, &b->ev, when + gap);
}

void hxe_button_set(hxe_button *b, bool pressed) {
    if (pressed == b->pressed) return;
    b->pressed = pressed;
    contact(b, pressed);
    if (!b->bounce_time) { hxe_sched_cancel(b->sched, &b->ev); return; }
    /* an even number of extra edges, so it settles where it's heading */
    b->left = 2 * (2 + (int)(next_rand(b) % 3));
    b->gap = b->bounce_time / 3;
    hxe_sched_at(b->sched, &b->ev, hxe_sched_now(b->sched) + b->gap);
}

void hxe_button_init(hxe_button *b, const char *name, hxe_net *net, hxe_sched *s, bool to_supply,
                     hxe_time bounce_time) {
    *b = (hxe_button){ .name = name, .net = net, .sched = s, .to_supply = to_supply,
                       .bounce_time = bounce_time, .seed = 0x2545F491u };
    for (const char *p = name; p && *p; p++) b->seed = b->seed * 31u + (uint8_t)*p;
    hxe_event_init(&b->ev, on_bounce, b);
    hxe_net_attach(net, &b->drv);
}
