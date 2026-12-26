/* fw/exint.c -- external and pin-change interrupts: INT0 (PD2) on falling
 * edges toggles PB5 and counts in GPIOR0; INT1 (PD3) in low-level mode counts
 * in GPIOR2 and turns itself off after 5 (it fires again and again while the
 * pin is low); PCINT0 (PB0) counts every change in GPIOR1. PD2, PD3 and PB0
 * are inputs with pull-ups; the test drives them. */
#include "m328p.h"

ISR(INT0_vect) { PINB = 1 << 5; GPIOR0++; }
ISR(INT1_vect) { if (++GPIOR2 == 5) EIMSK &= (uint8_t)~(1 << 1); }
ISR(PCINT0_vect) { GPIOR1++; }

int main(void) {
    DDRB = 1 << 5;
    PORTB = 1 << 0;                       /* PB0: pull-up */
    PORTD = (1 << 2) | (1 << 3);          /* PD2, PD3: pull-ups */
    EICRA = 2 << 0;                       /* INT0 falling, INT1 low level */
    EIFR = 3;
    EIMSK = 3;
    PCMSK0 = 1 << 0;
    PCIFR = 1;
    PCICR = 1;
    SMCR = 1;                             /* idle */
    sei();
    for (;;) sleep_cpu();
}
