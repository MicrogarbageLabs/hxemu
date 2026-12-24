/* fw/pwm.c -- Timer0 fast PWM on OC0A (PD6, the Uno's D6), non-inverting,
 * OCR0A = 64, clk/8: a 256-tick period high for 65 ticks. Then sleeps; the
 * test watches the pin. */
#include "m328p.h"

int main(void) {
    DDRD = 1 << 6;
    OCR0A = 64;
    TCCR0A = (2 << 6) | 3;            /* COM0A = 2 (clear on match, set at BOTTOM), WGM = 3 (fast PWM) */
    TCCR0B = 2;                       /* clk/8 */
    SMCR = 1;
    for (;;) sleep_cpu();
}
