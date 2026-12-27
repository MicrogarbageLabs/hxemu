/* fw/tick.c -- a millisecond tick from Timer0's compare A interrupt (CTC,
 * OCR0A = 249, clk/64: every 250 * 64 = 16000 cycles), with the CPU asleep
 * between ticks. After 10 ticks main sets PB0 and echoes what USART0 receives
 * (at 9600 baud, in its receive interrupt) until it gets a '.', then returns. */
#include "m328p.h"

static volatile uint8_t ticks;
static volatile uint8_t rx, have_rx;

ISR(TIMER0_COMPA_vect) { ticks++; }
ISR(USART_RX_vect) { rx = UDR0; have_rx = 1; }

int main(void) {
    DDRB = 1;
    TCCR0A = 2;                       /* CTC */
    OCR0A = 249;
    TIMSK0 = 1 << 1;                  /* OCIE0A */
    TCCR0B = 3;                       /* clk/64 */
    UBRR0L = 103;
    UCSR0B = (1 << RXEN0) | (1 << TXEN0) | (1 << RXCIE0);
    SMCR = 1;                         /* sleep enabled, idle */
    sei();
    while (ticks < 10) sleep_cpu();
    PORTB = 1;
    for (;;) {
        while (!have_rx) sleep_cpu();
        have_rx = 0;
        uint8_t c = rx;
        while (!(UCSR0A & (1 << UDRE0))) {}
        UDR0 = c;
        UCSR0A = 1 << TXC0;           /* clear TXC0 (write 1) after UDR0: cleared before, the frame still going out could set it again */
        if (c == '.') break;
    }
    while (!(UCSR0A & (1 << TXC0))) {}
    return 0;
}
