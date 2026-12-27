/* hxe_avr_wdt.h -- the megaAVR watchdog (WDTCSR), with WDTON unprogrammed
 * (safety level 1).
 *
 * It counts its own 128 kHz oscillator: a timeout is 2K to 1024K of its
 * cycles (16 ms to 8 s) after it was enabled or last cleared by WDR. On a
 * timeout, interrupt mode sets WDIF; system reset mode resets the chip and sets
 * WDRF in MCUSR; interrupt and system reset mode interrupts first, the vector
 * clears WDIE, and the next timeout resets.
 *
 * Enabling it is free; turning WDE off or changing the timeout takes the timed
 * sequence: WDCE and WDE written together, then the change within 4 cycles.
 * WDE can't be turned off while WDRF is set. After a watchdog reset WDE is
 * still set (WDRF forces it) and the timeout is back to 16 ms, so firmware that
 * doesn't clear WDRF and stop the watchdog early resets again and again, as on
 * the chip. With the WDTON fuse programmed (always_on) it runs from reset in
 * reset mode and WDE can't be cleared; the timeout still changes by the timed
 * sequence. Changing the timeout doesn't restart the count, so a shorter one
 * can expire at once; the datasheet's advice to WDR first holds here too. */
#ifndef HXE_AVR_WDT_H
#define HXE_AVR_WDT_H

#include "hxe_avr.h"

typedef struct hxe_avr_wdt {
    hxe_avr   *cpu;
    hxe_sched *sched;
    hxe_event  ev;
    int        vec;
    uint8_t   *mcusr;            /* the chip's MCUSR: WDRF is bit 3 */
    void     (*reset)(void *ctx);/* a system reset (the chip's) */
    void      *reset_ctx;
    uint8_t    wdtcsr;
    hxe_time   start;            /* the count's zero: enable or WDR */
    hxe_time   wdce_until;       /* the timed sequence's window ends */
    uint64_t   resets;           /* watchdog resets so far */
    bool       always_on;        /* the WDTON fuse programmed: on from reset, reset mode, can't be stopped */
} hxe_avr_wdt;

void hxe_avr_wdt_init(hxe_avr_wdt *w, hxe_avr *cpu, hxe_space *data, uint16_t wdtcsr, int vec,
                      uint8_t *mcusr, void (*reset)(void *ctx), void *reset_ctx);
void hxe_avr_wdt_ack(hxe_avr_wdt *w, int vec);
void hxe_avr_wdt_wdr(hxe_avr_wdt *w);          /* the WDR instruction */
void hxe_avr_wdt_reset(hxe_avr_wdt *w);        /* after a chip reset: WDE stays while WDRF is set */
hxe_time hxe_avr_wdt_timeout(const hxe_avr_wdt *w);

#endif
