/* hxe_avr_spi.c -- ATmega48/88/168/328 datasheet, chapter 19 (SPI). */
#include "hxe_avr_spi.h"

enum { R_SPCR, R_SPSR, R_SPDR };
/* SPCR */
enum { SPIE = 0x80, SPE = 0x40, DORD = 0x20, MSTR = 0x10 };
/* SPSR */
enum { SPIF = 0x80, WCOL = 0x40, SPI2X = 0x01 };

static void irqs(hxe_avr_spi *s) {
    hxe_avr_irq(s->cpu, s->vec, (s->spsr & SPIF) && (s->spcr & SPIE) && (s->spcr & SPE));
}

hxe_time hxe_avr_spi_sck_period(const hxe_avr_spi *s) {
    static const uint8_t div[4] = { 4, 16, 64, 128 };
    unsigned d = div[s->spcr & 3];
    if (s->spsr & SPI2X) d /= 2;
    return s->cpu->period * d;
}

static hxe_spi_fmt fmt(const hxe_avr_spi *s) {
    return (hxe_spi_fmt){ .mode = (uint8_t)((s->spcr >> 2) & 3), .lsb_first = s->spcr & DORD,
                          .sck_period = hxe_avr_spi_sck_period(s) };
}

static bool master(const hxe_avr_spi *s) { return (s->spcr & (SPE | MSTR)) == (SPE | MSTR); }

/* a master whose SS is an input driven low becomes a slave */
static void check_ss(hxe_avr_spi *s) {
    if (!master(s) || (s->ss_port->ddr & (1u << s->ss_bit))) return;
    if (hxe_net_bit(&s->ss_port->net[s->ss_bit])) return;
    s->spcr &= (uint8_t)~MSTR;
    s->spsr |= SPIF;
    if (s->busy) { hxe_sched_cancel(s->sched, &s->done); s->busy = false; }
    irqs(s);
}

static void on_ss(void *ctx, hxe_net *n, hxe_level lvl, hxe_time t) {
    (void)n; (void)lvl; (void)t;
    check_ss(ctx);
}

static void on_done(void *ctx, hxe_time when) {
    hxe_avr_spi *s = ctx;
    hxe_spi_fmt f = fmt(s);
    s->busy = false;
    s->rx = hxe_spi_xfer(&s->bus, &s->self, s->shift, &f, when);
    s->shift = s->rx;
    s->spsr |= SPIF;
    irqs(s);
}

/* a master device on the bus clocked a byte into the SPI as a slave */
static int slave_xfer(void *ctx, uint8_t mosi, const hxe_spi_fmt *f, hxe_time t) {
    hxe_avr_spi *s = ctx;
    (void)f; (void)t;
    if ((s->spcr & (SPE | MSTR)) != SPE) return -1;
    uint8_t out = s->shift;
    s->rx = s->shift = mosi;
    s->spsr |= SPIF;
    irqs(s);
    return out;
}

static void clear_spif(hxe_avr_spi *s) {
    if (s->spif_seen) { s->spsr &= (uint8_t)~(SPIF | WCOL); s->spif_seen = false; irqs(s); }
}

static uint8_t spi_read(void *dev, unsigned reg, const hxe_access *a) {
    hxe_avr_spi *s = dev;
    switch (reg) {
    case R_SPCR: return s->spcr;
    case R_SPSR:
        if (!a->debug && (s->spsr & SPIF)) s->spif_seen = true;
        return s->spsr;
    default:
        if (!a->debug) clear_spif(s);
        return s->rx;
    }
}

static void spi_write(void *dev, unsigned reg, uint8_t v, const hxe_access *a) {
    hxe_avr_spi *s = dev;
    (void)a;
    switch (reg) {
    case R_SPCR:
        s->spcr = v;
        if (!(v & SPE) && s->busy) { hxe_sched_cancel(s->sched, &s->done); s->busy = false; }
        check_ss(s);
        break;
    case R_SPSR: s->spsr = (uint8_t)((s->spsr & ~SPI2X) | (v & SPI2X)); break;
    default:
        clear_spif(s);
        if (s->busy) { s->spsr |= WCOL; break; }            /* written mid-transfer: lost */
        s->shift = v;
        if (master(s)) {
            s->busy = true;
            hxe_sched_at(s->sched, &s->done, hxe_sched_now(s->sched) + 8 * hxe_avr_spi_sck_period(s));
        }
        break;
    }
    irqs(s);
}

void hxe_avr_spi_ack(hxe_avr_spi *s, int vec) {
    if (vec == s->vec) { s->spsr &= (uint8_t)~SPIF; s->spif_seen = false; irqs(s); }
}

void hxe_avr_spi_init(hxe_avr_spi *s, hxe_avr *cpu, hxe_space *data, uint16_t spcr, int vec,
                      hxe_avr_port *ss_port, int ss_bit) {
    *s = (hxe_avr_spi){ .cpu = cpu, .sched = cpu->sched, .vec = vec, .ss_port = ss_port, .ss_bit = ss_bit };
    s->bus.name = "SPI";
    s->self = (hxe_spi_dev){ .cs = &ss_port->net[ss_bit], .xfer = slave_xfer, .ctx = s, .name = "the chip's SPI" };
    hxe_spi_attach(&s->bus, &s->self);
    hxe_event_init(&s->done, on_done, s);
    hxe_net_listen(&ss_port->net[ss_bit], &s->ss_lis, on_ss, s);
    hxe_space_map_io(data, spcr + R_SPCR, "SPCR", spi_read, spi_write, s, R_SPCR);
    hxe_space_map_io(data, spcr + R_SPSR, "SPSR", spi_read, spi_write, s, R_SPSR);
    hxe_space_map_io(data, spcr + R_SPDR, "SPDR", spi_read, spi_write, s, R_SPDR);
}

void hxe_avr_spi_reset(hxe_avr_spi *s) {
    hxe_sched_cancel(s->sched, &s->done);
    s->spcr = s->spsr = s->shift = s->rx = 0;
    s->busy = s->spif_seen = false;
    irqs(s);
}
