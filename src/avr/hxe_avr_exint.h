/* hxe_avr_exint.h -- the megaAVR's external interrupts (INT0, INT1: EICRA,
 * EIMSK, EIFR) and pin-change interrupts (PCICR, PCIFR, PCMSK0-2).
 *
 * Both watch the port pins' digital levels, whoever drives them: a device on
 * the board, or the chip itself through an output (firmware can trigger its own
 * interrupt by writing the pin, as on the chip). INTn's sense control picks low
 * level, any change, falling or rising edge; in low-level mode there is no flag
 * and the vector's line follows the pin while it's low. A pin-change group's
 * flag sets on any change of a pin enabled in its mask. Flags clear when their
 * vector runs, or by writing 1.
 *
 * The chip's two-to-three-cycle input synchronizer isn't modelled: a change
 * is seen at the instruction boundary after it. */
#ifndef HXE_AVR_EXINT_H
#define HXE_AVR_EXINT_H

#include "hxe_avr.h"
#include "hxe_avr_port.h"

typedef struct hxe_avr_exint {
    hxe_avr      *cpu;
    hxe_avr_port *pcport[3];        /* PCINT0-7, 8-15, 16-23 */
    hxe_avr_port *intport[2];       /* INT0, INT1 */
    int           intbit[2];
    int           vec_int0, vec_pcint0;   /* INT1 is vec_int0 + 1; PCINT1, PCINT2 follow PCINT0 */
    uint8_t       eicra, eimsk, eifr, pcicr, pcifr, pcmsk[3];
    uint8_t       last[3];          /* the pins' levels as last seen, per pin-change group */
    /* INTF0's rising edge (the ADC's auto trigger source 2) */
    void        (*on_int0)(void *ctx, hxe_time when);
    void         *on_int0_ctx;
} hxe_avr_exint;

/* registers at their ATmega48/88/168/328 addresses are mapped by the chip:
 * EICRA, EIMSK, EIFR, PCICR, PCIFR, PCMSK0 (PCMSK1, 2 follow) */
void hxe_avr_exint_init(hxe_avr_exint *x, hxe_avr *cpu, hxe_space *data,
                        uint16_t eicra, uint16_t eimsk, uint16_t eifr,
                        uint16_t pcicr, uint16_t pcifr, uint16_t pcmsk0,
                        hxe_avr_port *pc0, hxe_avr_port *pc1, hxe_avr_port *pc2,
                        hxe_avr_port *int0_port, int int0_bit, hxe_avr_port *int1_port, int int1_bit,
                        int vec_int0, int vec_pcint0);
void hxe_avr_exint_ack(hxe_avr_exint *x, int vec);
void hxe_avr_exint_reset(hxe_avr_exint *x);

#endif
