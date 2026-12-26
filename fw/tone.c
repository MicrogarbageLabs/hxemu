/* fw/tone.c -- a buzzer on D9: Timer1 in CTC mode toggles OC1A, 440 Hz for
 * 200 ms then 880 Hz for 200 ms, then silence. */
#include "m328p.h"

static void wait_ms(uint16_t ms) {        /* Timer0 CTC at /64: 1 ms a compare */
    OCR0A = 249; TCCR0A = 2; TCCR0B = 3;
    while (ms--) { TIFR0 = 1 << OCF0A; while (!(TIFR0 & (1 << OCF0A))) {} }
    TCCR0B = 0;
}

static void tone(uint16_t top) {          /* f = 16 MHz / (2 * 8 * (top + 1)) */
    OCR1AH = (uint8_t)(top >> 8); OCR1AL = (uint8_t)top;
    TCCR1A = 1 << 6;                      /* toggle OC1A */
    TCCR1B = (1 << WGM12) | 2;            /* CTC, /8 */
}

int main(void) {
    DDRB = 1 << 1;
    tone(2271);                           /* 440.1 Hz */
    wait_ms(200);
    TCCR1B = 0; TCNT1H = 0; TCNT1L = 0;
    tone(1135);                           /* 880.3 Hz */
    wait_ms(200);
    TCCR1B = 0;
    TCCR1A = 0;
    PORTB = 0;
    wait_ms(100);
    return 0;
}
