/* fw/blink.c -- PB5 (the Uno's LED, D13) toggled every 250 Timer0 overflows,
 * polling TOV0: Timer0 in normal mode at clk/64 overflows every 1.024 ms at
 * 16 MHz, so the LED changes every 256 ms. Four changes, then main returns. */
#include "m328p.h"

int main(void) {
    DDRB = 1 << 5;
    TCCR0A = 0;
    TCCR0B = 3;                       /* clk/64 */
    for (uint8_t n = 0; n < 4; n++) {
        for (uint8_t i = 0; i < 250; i++) {
            while (!(TIFR0 & (1 << TOV0))) {}
            TIFR0 = 1 << TOV0;        /* write 1 to clear */
        }
        PINB = 1 << 5;                /* writing PINB toggles PORTB */
    }
    return 0;
}
