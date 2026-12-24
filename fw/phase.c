/* fw/phase.c -- Timer1 in 8-bit phase correct PWM at clk/64, as the Arduino
 * core sets it up, with OC1B (PB2, D10) non-inverting at OCR1B = 128: a period
 * of 510 ticks (2.04 ms), high for 256 of them (1.024 ms). Then sleeps. */
#include "m328p.h"

int main(void) {
    DDRB = 1 << 2;
    OCR1BH = 0;
    OCR1BL = 128;
    TCCR1A = (2 << 4) | 1;            /* COM1B = 2; WGM10: mode 1 */
    TCCR1B = 3;                       /* clk/64 */
    SMCR = 1;
    for (;;) sleep_cpu();
}
