/* fw/button.c -- a button on D2 (to ground, INPUT_PULLUP) toggles the LED on
 * D13, debounced: Timer2 samples it every 1 ms and a press counts after 5
 * steady samples. INT0 counts every raw falling edge, bounces and all, to
 * show why. D12's LED is on through the pull-up only (pinMode forgotten), and
 * D6's is 25 % PWM. Runs until the test has pressed enough. */
#include "m328p.h"

static volatile uint8_t raw, presses, stable, last = 1;

ISR(INT0_vect) { raw++; }

ISR(TIMER2_COMPA_vect) {
    uint8_t now = (PIND >> 2) & 1;
    if (now == last) { if (stable < 5) stable++; }
    else { last = now; stable = 0; }
    if (stable == 4 && !now) { presses++; PINB = 1 << 5; }   /* steady low: a press */
}

int main(void) {
    uart_init();
    DDRB = 1 << 5;
    PORTB = 1 << 4;                       /* D12: "on", but it's an input: only the pull-up lights it */
    DDRD |= 1 << 6;
    PORTD = 1 << 2;                       /* D2: pull-up */
    EICRA = 2;                            /* INT0 falling */
    EIMSK = 1;
    OCR2A = 249;                          /* Timer2 CTC at /64: 1 ms */
    TCCR2A = 2;
    TCCR2B = 4;
    TIMSK2 = 1 << 1;
    OCR0A = 63;                           /* Timer0 fast PWM on OC0A (D6): high 64 of 256 ticks */
    TCCR0A = (2 << 6) | 3;
    TCCR0B = 1;
    sei();
    while (presses < 3) {}
    uart_puts("P ");
    uart_putu(presses);
    uart_puts(" R ");
    uart_putu(raw);
    uart_putc('\n');
    uart_flush();
    return 0;
}
