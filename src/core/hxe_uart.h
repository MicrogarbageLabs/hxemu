/* hxe_uart.h -- a UART wire: frames, not bits.
 *
 * Each end is a USART or a device (a host terminal, a GPS model). A frame
 * carries its data and how it was sent (the bit time, data bits, parity, stop
 * bits), and arrives at the peer when its last stop bit ends. The receiver
 * compares the frame's format with its own: a bit time more than a few percent
 * off, or a different frame length, is a framing error, as it would be on the
 * wire. */
#ifndef HXE_UART_H
#define HXE_UART_H

#include "hxe_time.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct hxe_uart_frame {
    uint16_t data;           /* 5 to 9 bits */
    hxe_time bit_time;       /* one bit, in fs */
    uint8_t  bits;           /* data bits */
    uint8_t  parity;         /* 0 none, 1 odd, 2 even */
    uint8_t  stop;           /* 1 or 2 */
    bool     brk;            /* a break: the line held low for the frame */
} hxe_uart_frame;

typedef struct hxe_uart_end hxe_uart_end;
typedef void (*hxe_uart_rx_fn)(void *ctx, const hxe_uart_frame *f, hxe_time t);

struct hxe_uart_end {
    hxe_uart_rx_fn rx;       /* a frame arrived from the peer */
    void          *ctx;
    hxe_uart_end  *peer;
};

static inline void hxe_uart_connect(hxe_uart_end *a, hxe_uart_end *b) { a->peer = b; b->peer = a; }

/* the frame's length on the wire: start, data, parity, stop */
static inline unsigned hxe_uart_frame_bits(const hxe_uart_frame *f) {
    return 1u + f->bits + (f->parity ? 1u : 0u) + f->stop;
}

/* called by the sender when the frame's last stop bit ends */
static inline void hxe_uart_deliver(hxe_uart_end *from, const hxe_uart_frame *f, hxe_time t) {
    if (from->peer && from->peer->rx) from->peer->rx(from->peer->ctx, f, t);
}

/* whether a receiver set up for (bit_time, bits, parity) reads frame f
 * correctly: within 2.5 % on the bit time (the datasheets' recommended
 * maximum error at 8N1 is about 2 %) and the same frame layout */
static inline bool hxe_uart_compatible(const hxe_uart_frame *f, hxe_time bit_time, uint8_t bits, uint8_t parity) {
    hxe_time lo = bit_time - bit_time / 40, hi = bit_time + bit_time / 40;
    return f->bit_time >= lo && f->bit_time <= hi && f->bits == bits && f->parity == parity && !f->brk;
}

#endif
