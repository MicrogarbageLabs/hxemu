/* hxe_avr_wdt.c -- ATmega48/88/168/328 datasheet, section 10.9 (Watchdog
 * Timer). */
#include "hxe_avr_wdt.h"

enum { WDIF = 0x80, WDIE = 0x40, WDP3 = 0x20, WDCE = 0x10, WDE = 0x08, WDP = 0x27 };
enum { WDRF = 0x08 };

#define OSC_PERIOD HXE_NS(7812) + HXE_PS(500)   /* 128 kHz */

hxe_time hxe_avr_wdt_timeout(const hxe_avr_wdt *w) {
    unsigned p = (w->wdtcsr & 7) | ((w->wdtcsr & WDP3) ? 8 : 0);
    if (p > 9) p = 9;                           /* 10-15 reserved */
    return (hxe_time)(2048u << p) * (OSC_PERIOD);
}

static bool running(const hxe_avr_wdt *w) { return w->wdtcsr & (WDE | WDIE); }

static void irqs(hxe_avr_wdt *w) {
    hxe_avr_irq(w->cpu, w->vec, (w->wdtcsr & WDIF) && (w->wdtcsr & WDIE));
}

static void reschedule(hxe_avr_wdt *w) {
    if (!running(w)) { hxe_sched_cancel(w->sched, &w->ev); return; }
    hxe_time due = w->start + hxe_avr_wdt_timeout(w), now = hxe_sched_now(w->sched);
    hxe_sched_at(w->sched, &w->ev, due < now ? now : due);
}

static void on_timeout(void *ctx, hxe_time when) {
    hxe_avr_wdt *w = ctx;
    w->start = when;
    if (w->wdtcsr & WDIE) {
        w->wdtcsr |= WDIF;
        irqs(w);
    } else if (w->wdtcsr & WDE) {
        *w->mcusr |= WDRF;
        w->resets++;
        w->reset(w->reset_ctx);                 /* calls hxe_avr_wdt_reset */
        return;
    }
    reschedule(w);
}

void hxe_avr_wdt_wdr(hxe_avr_wdt *w) {
    w->start = hxe_sched_now(w->sched);
    reschedule(w);
}

static uint8_t wdt_read(void *dev, unsigned reg, const hxe_access *a) {
    hxe_avr_wdt *w = dev;
    (void)reg; (void)a;
    uint8_t v = w->wdtcsr;
    if (w->wdce_until && hxe_sched_now(w->sched) <= w->wdce_until) v |= WDCE;
    return v;
}

static void wdt_write(void *dev, unsigned reg, uint8_t v, const hxe_access *a) {
    hxe_avr_wdt *w = dev;
    (void)reg; (void)a;
    hxe_time now = hxe_sched_now(w->sched);
    bool was = running(w);
    uint8_t r = w->wdtcsr;
    if (v & WDIF) r &= (uint8_t)~WDIF;          /* write 1 to clear */
    r = (uint8_t)((r & ~WDIE) | (v & WDIE));
    if (w->wdce_until && now <= w->wdce_until) {   /* inside the timed sequence: WDE and the timeout */
        r = (uint8_t)((r & ~(WDE | WDP)) | (v & (WDE | WDP)));
        w->wdce_until = 0;
    } else if ((v & (WDCE | WDE)) == (WDCE | WDE)) {
        w->wdce_until = now + 4 * w->cpu->period;
        r |= WDE;
    } else {
        r |= v & WDE;                           /* setting WDE needs no sequence */
    }
    if (*w->mcusr & WDRF) r |= WDE;             /* WDRF holds WDE on */
    if (w->always_on) r = (uint8_t)((r | WDE) & ~WDIE);   /* WDTON: reset mode, always */
    w->wdtcsr = r;
    if (!was && running(w)) w->start = now;
    irqs(w);
    reschedule(w);
}

void hxe_avr_wdt_ack(hxe_avr_wdt *w, int vec) {
    if (vec != w->vec) return;
    w->wdtcsr &= (uint8_t)~WDIF;
    if (w->wdtcsr & WDE) w->wdtcsr &= (uint8_t)~WDIE;   /* interrupt and reset mode: next time, reset */
    irqs(w);
}

void hxe_avr_wdt_reset(hxe_avr_wdt *w) {
    w->wdtcsr = (*w->mcusr & WDRF) || w->always_on ? WDE : 0;
    w->wdce_until = 0;
    w->start = hxe_sched_now(w->sched);
    irqs(w);
    reschedule(w);
}

void hxe_avr_wdt_init(hxe_avr_wdt *w, hxe_avr *cpu, hxe_space *data, uint16_t wdtcsr, int vec,
                      uint8_t *mcusr, void (*reset)(void *ctx), void *reset_ctx) {
    *w = (hxe_avr_wdt){ .cpu = cpu, .sched = cpu->sched, .vec = vec, .mcusr = mcusr,
                        .reset = reset, .reset_ctx = reset_ctx };
    hxe_event_init(&w->ev, on_timeout, w);
    hxe_space_map_io(data, wdtcsr, "WDTCSR", wdt_read, wdt_write, w, 0);
}
