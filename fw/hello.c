/* fw/hello.c -- a line out of USART0 at 115200 baud (U2X0, UBRR0 = 16), then
 * one at 9600 (UBRR0 = 103), waiting for TXC0 before changing speed. */
#include "m328p.h"

static void put(char c) {
    while (!(UCSR0A & (1 << UDRE0))) {}
    UDR0 = (uint8_t)c;
}

static void puts_(const char *s) { while (*s) put(*s++); }

int main(void) {
    UCSR0A = 1 << U2X0;
    UBRR0H = 0;
    UBRR0L = 16;                      /* 16 MHz / (8 * 17) = 117647 baud, 2.1 % fast */
    UCSR0B = 1 << TXEN0;
    UCSR0C = 0x06;                    /* 8N1 */
    puts_("hello, hxemu\n");
    while (!(UCSR0A & (1 << TXC0))) {}
    UCSR0A = (1 << TXC0);             /* clear TXC0; U2X0 off */
    UBRR0L = 103;                     /* 16 MHz / (16 * 104) = 9615 baud */
    puts_("9600\n");
    while (!(UCSR0A & (1 << TXC0))) {}
    return 0;
}
