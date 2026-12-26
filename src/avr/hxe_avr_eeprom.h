/* hxe_avr_eeprom.h -- the megaAVR data EEPROM (EECR, EEDR, EEARL/H).
 *
 * A read (EERE) puts the byte in EEDR at once and halts the CPU for 4 cycles.
 * A write takes EEMPE and then EEPE within 4 cycles (EEPE alone does nothing),
 * halts the CPU 2 cycles, and lasts 3.4 ms (erase and write), or 1.8 ms
 * (EEPM: erase only, which leaves 0xFF; write only, which can only clear
 * bits). EEPE reads 1 until it's done, and while it is EERE and writes to
 * EEAR are ignored, as the datasheet says. The ready interrupt is raised for as
 * long as EERIE is set and no write runs.
 *
 * The memory is the chip's (it survives resets); dirty says a write changed
 * it, for saving it back to a file. */
#ifndef HXE_AVR_EEPROM_H
#define HXE_AVR_EEPROM_H

#include "hxe_avr.h"

typedef struct hxe_avr_eeprom {
    hxe_avr   *cpu;
    hxe_sched *sched;
    hxe_event  done;
    int        vec;
    uint8_t   *mem;
    uint16_t   size;
    uint8_t    eecr, eedr;
    uint16_t   eear;
    hxe_time   eempe_until;
    bool       writing, dirty;
    uint16_t   w_addr;
    uint8_t    w_data, w_mode;
    uint64_t   writes;           /* completed writes (wear, roughly) */
} hxe_avr_eeprom;

/* registers from eecr: EECR, EEDR, EEARL, EEARH */
void hxe_avr_eeprom_init(hxe_avr_eeprom *e, hxe_avr *cpu, hxe_space *data, uint16_t eecr, int vec,
                         uint8_t *mem, uint16_t size);
void hxe_avr_eeprom_reset(hxe_avr_eeprom *e);   /* a write in progress completes */

#endif
