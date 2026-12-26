/* hxe_avr_usart.c -- ATmega48/88/168/328 datasheet, chapter 20 (USART0). */
#include "hxe_avr_usart.h"
#include "core/hxe_log.h"

enum { R_A, R_B, R_C, R_UBRRL = 4, R_UBRRH, R_UDR };
/* UCSRnA */
enum { RXC = 0x80, TXC = 0x40, UDRE = 0x20, FE = 0x10, DOR = 0x08, UPE = 0x04, U2X = 0x02 };
/* UCSRnB */
enum { RXCIE = 0x80, TXCIE = 0x40, UDRIE = 0x20, RXEN = 0x10, TXEN = 0x08, UCSZ2 = 0x04, RXB8 = 0x02, TXB8 = 0x01 };

static uint8_t data_bits(const hxe_avr_usart *u) {
    unsigned z = ((u->ucsrc >> 1) & 3) | ((u->ucsrb & UCSZ2) ? 4 : 0);
    return z == 7 ? 9 : (uint8_t)(5 + (z & 3));        /* 0-3: 5-8 bits; 7: 9 bits; 4-6 reserved */
}
static uint8_t parity(const hxe_avr_usart *u) {
    unsigned p = (u->ucsrc >> 4) & 3;
    return p == 3 ? 1 : p == 2 ? 2 : 0;                /* UPM 2: even, 3: odd */
}
static uint8_t stop_bits(const hxe_avr_usart *u) { return (u->ucsrc & 0x08) ? 2 : 1; }

hxe_time hxe_avr_usart_bit_time(const hxe_avr_usart *u) {
    return (hxe_time)(u->ubrr + 1u) * ((u->ucsra & U2X) ? 8u : 16u) * u->cpu->period;
}

static void irqs(hxe_avr_usart *u) {
    hxe_avr_irq(u->cpu, u->vec_rx, (u->ucsra & RXC) && (u->ucsrb & RXCIE));
    hxe_avr_irq(u->cpu, u->vec_udre, (u->ucsra & UDRE) && (u->ucsrb & UDRIE));
    hxe_avr_irq(u->cpu, u->vec_tx, (u->ucsra & TXC) && (u->ucsrb & TXCIE));
}

static hxe_uart_frame frame(const hxe_avr_usart *u, uint16_t data) {
    return (hxe_uart_frame){ .data = data, .bit_time = hxe_avr_usart_bit_time(u), .bits = data_bits(u),
                             .parity = parity(u), .stop = stop_bits(u) };
}

static void start_shift(hxe_avr_usart *u, uint16_t data) {
    u->tx_shift = data;
    u->tx_busy = true;
    hxe_uart_frame f = frame(u, data);
    hxe_sched_at(u->sched, &u->tx_done, hxe_sched_now(u->sched) + hxe_uart_frame_bits(&f) * f.bit_time);
}

static void on_tx_done(void *ctx, hxe_time when) {
    hxe_avr_usart *u = ctx;
    hxe_uart_frame f = frame(u, u->tx_shift);
    hxe_uart_deliver(&u->end, &f, when);
    u->tx_busy = false;
    if (u->tx_full) {
        u->tx_full = false;
        u->ucsra |= UDRE;
        /* the next frame starts as this one's stop bit ends */
        u->tx_shift = u->tx_buf;
        u->tx_busy = true;
        hxe_sched_at(u->sched, &u->tx_done, when + hxe_uart_frame_bits(&f) * f.bit_time);
    } else {
        u->ucsra |= TXC;
    }
    irqs(u);
}

static void on_rx(void *ctx, const hxe_uart_frame *f, hxe_time t) {
    hxe_avr_usart *u = ctx;
    (void)t;
    if (!(u->ucsrb & RXEN)) return;
    uint8_t err = 0;
    if (!hxe_uart_compatible(f, hxe_avr_usart_bit_time(u), data_bits(u), parity(u))) err |= FE;
    if (u->nfifo == 2) {
        u->fifo[1].err |= DOR;          /* the new byte is lost; DOR shows with the byte before it */
        irqs(u);
        return;
    }
    uint16_t mask = (uint16_t)((1u << data_bits(u)) - 1);
    u->fifo[u->nfifo].data = (uint16_t)(err & FE ? (f->data ^ 0x55) & mask : f->data & mask);
    u->fifo[u->nfifo].err = err;
    u->nfifo++;
    u->ucsra |= RXC;
    irqs(u);
}

static uint8_t us_read(void *dev, unsigned reg, const hxe_access *a) {
    hxe_avr_usart *u = dev;
    switch (reg) {
    case R_A: {
        uint8_t v = u->ucsra & (uint8_t)~(FE | DOR | UPE);
        if (u->nfifo) v |= u->fifo[0].err;
        return v;
    }
    case R_B: {
        uint8_t v = u->ucsrb & (uint8_t)~RXB8;
        if (u->nfifo && (u->fifo[0].data & 0x100)) v |= RXB8;
        return v;
    }
    case R_C:     return u->ucsrc;
    case R_UBRRL: return (uint8_t)u->ubrr;
    case R_UBRRH: return (uint8_t)(u->ubrr >> 8);
    case R_UDR: {
        if (!u->nfifo) return 0;
        uint8_t v = (uint8_t)u->fifo[0].data;
        if (a->debug) return v;
        u->fifo[0] = u->fifo[1];
        u->nfifo--;
        if (!u->nfifo) u->ucsra &= (uint8_t)~RXC;
        irqs(u);
        return v;
    }
    }
    return 0;
}

static void us_write(void *dev, unsigned reg, uint8_t v, const hxe_access *a) {
    hxe_avr_usart *u = dev;
    (void)a;
    switch (reg) {
    case R_A:
        if (v & TXC) u->ucsra &= (uint8_t)~TXC;         /* write 1 to clear */
        u->ucsra = (uint8_t)((u->ucsra & ~(U2X | 1)) | (v & (U2X | 1)));
        break;
    case R_B:
        if (!(v & RXEN)) { u->nfifo = 0; u->ucsra &= (uint8_t)~RXC; }   /* disabling flushes */
        u->ucsrb = (uint8_t)((u->ucsrb & RXB8) | (v & ~RXB8));
        break;
    case R_C:
        u->ucsrc = v;
        if ((v & 0xC0) && !u->sync_reported) {
            hxe_log(HXE_WARN, "%s: synchronous and SPI modes aren't modelled; running asynchronous", u->name);
            u->sync_reported = true;
        }
        break;
    case R_UBRRL: u->ubrr = (uint16_t)((u->ubrr & 0x0F00) | v); break;
    case R_UBRRH: u->ubrr = (uint16_t)((u->ubrr & 0x00FF) | ((v & 0x0F) << 8)); break;
    case R_UDR: {
        if (!(u->ucsrb & TXEN)) break;
        uint16_t d = (uint16_t)(v | ((u->ucsrb & TXB8) ? 0x100 : 0));
        if (!u->tx_busy) start_shift(u, d);
        else if (!u->tx_full) { u->tx_buf = d; u->tx_full = true; u->ucsra &= (uint8_t)~UDRE; }
        /* written with UDRE clear: the byte is lost, as on the chip */
        break;
    }
    }
    irqs(u);
}

void hxe_avr_usart_ack(hxe_avr_usart *u, int vec) {
    if (vec == u->vec_tx) { u->ucsra &= (uint8_t)~TXC; irqs(u); }   /* only TXC clears by its vector */
}

void hxe_avr_usart_init(hxe_avr_usart *u, const char *name, hxe_avr *cpu, hxe_space *data,
                        uint16_t ucsra, int vec_rx, int vec_udre, int vec_tx) {
    *u = (hxe_avr_usart){ .name = name, .cpu = cpu, .sched = cpu->sched,
                          .vec_rx = vec_rx, .vec_udre = vec_udre, .vec_tx = vec_tx,
                          .ucsra = UDRE, .ucsrc = 0x06 };
    u->end.rx = on_rx;
    u->end.ctx = u;
    hxe_event_init(&u->tx_done, on_tx_done, u);
    hxe_space_map_io(data, ucsra + R_A,     "UCSR0A", us_read, us_write, u, R_A);
    hxe_space_map_io(data, ucsra + R_B,     "UCSR0B", us_read, us_write, u, R_B);
    hxe_space_map_io(data, ucsra + R_C,     "UCSR0C", us_read, us_write, u, R_C);
    hxe_space_map_io(data, ucsra + R_UBRRL, "UBRR0L", us_read, us_write, u, R_UBRRL);
    hxe_space_map_io(data, ucsra + R_UBRRH, "UBRR0H", us_read, us_write, u, R_UBRRH);
    hxe_space_map_io(data, ucsra + R_UDR,   "UDR0",   us_read, us_write, u, R_UDR);
}

void hxe_avr_usart_reset(hxe_avr_usart *u) {
    hxe_sched_cancel(u->sched, &u->tx_done);
    u->ucsra = UDRE; u->ucsrb = 0; u->ucsrc = 0x06; u->ubrr = 0;
    u->tx_busy = u->tx_full = false;
    u->nfifo = 0;
    irqs(u);
}
