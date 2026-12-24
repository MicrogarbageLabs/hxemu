/* fw/timers.c -- Timer1 and Timer2:
 *   - a 16-bit write and read of TCNT1 through TEMP (timer stopped), the bytes
 *     read left in GPIOR1 (low) and GPIOR2 (high);
 *   - Timer1 fast PWM with TOP = ICR1 = 1999 at clk/8 (1 ms), OC1A (PB1, D9)
 *     non-inverting with OCR1A = 499: high for 500 ticks, 250 us;
 *   - Timer2 CTC with OCR2A = 124 at clk/128, toggling OC2A (PB3, D11) every
 *     125 ticks (1 ms).
 * Then sleeps; the test watches the pins. */
#include "m328p.h"

int main(void) {
    TCCR1B = 0;
    TCNT1H = 0x12;                    /* the high byte waits in TEMP... */
    TCNT1L = 0x34;                    /* ...and goes in with the low one */
    uint8_t lo = TCNT1L;              /* reading the low byte latches the high one */
    uint8_t hi = TCNT1H;
    GPIOR1 = lo;
    GPIOR2 = hi;

    DDRB = (1 << 1) | (1 << 3);
    ICR1H = 1999 >> 8;  ICR1L = 1999 & 0xFF;
    OCR1AH = 499 >> 8;  OCR1AL = 499 & 0xFF;
    TCNT1H = 0;         TCNT1L = 0;
    TCCR1A = (2 << 6) | 2;            /* COM1A = 2; WGM11 */
    TCCR1B = (3 << 3) | 2;            /* WGM13, WGM12: mode 14; clk/8 */

    OCR2A = 124;
    TCCR2A = (1 << 6) | 2;            /* COM2A = 1 (toggle); CTC */
    TCCR2B = 5;                       /* clk/128 */

    SMCR = 1;
    for (;;) sleep_cpu();
}
