/* hxe_term.h -- a host terminal on a UART wire: frames from the chip go to a
 * byte sink (stdout, a window's console), bytes typed go to the chip as
 * frames, one after another at the line's speed.
 *
 * Typed bytes are host input, like a click in the window: they enter at the
 * simulated time they're queued. The format they're sent in comes from fmt
 * (usually the chip's USART settings, so the terminal always "matches the
 * baud rate"), or from a fixed frame when fmt is NULL. */
#ifndef HXE_TERM_H
#define HXE_TERM_H

#include "core/hxe_sched.h"
#include "core/hxe_uart.h"

typedef struct hxe_term {
    hxe_uart_end   end;
    hxe_sched     *sched;
    hxe_event      ev;
    void         (*out)(void *ctx, uint8_t byte, hxe_time t);   /* a frame arrived */
    void          *out_ctx;
    hxe_uart_frame (*fmt)(void *ctx);                           /* the format to send in */
    void          *fmt_ctx;
    hxe_uart_frame fixed;
    uint8_t        q[256];
    unsigned       qhead, qlen;
    hxe_time       line_free;                                    /* when the line is idle again */
} hxe_term;

void hxe_term_init(hxe_term *t, hxe_sched *s);
/* queue bytes to send; returns how many fit */
unsigned hxe_term_send(hxe_term *t, const uint8_t *b, unsigned n);

#endif
