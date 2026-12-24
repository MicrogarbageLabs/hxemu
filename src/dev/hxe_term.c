/* hxe_term.c */
#include "hxe_term.h"

static void term_rx(void *ctx, const hxe_uart_frame *f, hxe_time when) {
    hxe_term *t = ctx;
    if (t->out) t->out(t->out_ctx, (uint8_t)f->data, when);
}

static hxe_uart_frame format(hxe_term *t) {
    return t->fmt ? t->fmt(t->fmt_ctx) : t->fixed;
}

/* the frame at the head of the queue has finished arriving: deliver it */
static void term_next(void *ctx, hxe_time when) {
    hxe_term *t = ctx;
    if (!t->qlen) return;
    hxe_uart_frame f = format(t);
    f.data = t->q[t->qhead];
    t->qhead = (t->qhead + 1) % sizeof t->q;
    t->qlen--;
    hxe_uart_deliver(&t->end, &f, when);
    t->line_free = when;
    if (t->qlen) {
        hxe_uart_frame g = format(t);
        hxe_sched_at(t->sched, &t->ev, when + hxe_uart_frame_bits(&g) * g.bit_time);
    }
}

unsigned hxe_term_send(hxe_term *t, const uint8_t *b, unsigned n) {
    unsigned k = 0;
    while (k < n && t->qlen < sizeof t->q) {
        t->q[(t->qhead + t->qlen) % sizeof t->q] = b[k++];
        t->qlen++;
    }
    if (k && !hxe_event_pending(&t->ev)) {
        hxe_time now = hxe_sched_now(t->sched);
        hxe_time start = t->line_free > now ? t->line_free : now;
        hxe_uart_frame f = format(t);
        hxe_sched_at(t->sched, &t->ev, start + hxe_uart_frame_bits(&f) * f.bit_time);
    }
    return k;
}

void hxe_term_init(hxe_term *t, hxe_sched *s) {
    *t = (hxe_term){ .sched = s };
    t->end.rx = term_rx;
    t->end.ctx = t;
    t->fixed = (hxe_uart_frame){ .bit_time = HXE_FS_PER_S / 9600, .bits = 8, .stop = 1 };
    hxe_event_init(&t->ev, term_next, t);
}
