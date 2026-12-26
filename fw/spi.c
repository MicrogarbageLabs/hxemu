/* fw/spi.c -- SPI as master at fosc/4: reads a device's three ID bytes after
 * command 0x9F with SS (PB2) low, shows WCOL from writing SPDR mid-transfer,
 * then becomes a slave with 0x5A ready and prints what a master sends it. */
#include "m328p.h"

static uint8_t xfer(uint8_t v) {
    SPDR = v;
    while (!(SPSR & (1 << SPIF))) {}
    return SPDR;
}

int main(void) {
    uart_init();
    DDRB = (1 << 2) | (1 << 3) | (1 << 5);           /* SS, MOSI, SCK out */
    PORTB = 1 << 2;
    SPCR = (1 << SPE) | (1 << MSTR);
    PORTB &= (uint8_t)~(1 << 2);
    xfer(0x9F);
    uint8_t id[3];
    for (int i = 0; i < 3; i++) id[i] = xfer(0);
    PORTB |= 1 << 2;
    uart_puts("ID ");
    for (int i = 0; i < 3; i++) uart_puthex(id[i]);

    SPDR = 1;
    SPDR = 2;                                        /* mid-transfer: WCOL */
    uint8_t wcol = (SPSR >> WCOL) & 1;
    while (!(SPSR & (1 << SPIF))) {}
    (void)SPDR;
    uart_puts(" WCOL ");
    uart_putu(wcol);
    uart_putu((SPSR >> WCOL) & 1);                   /* cleared by SPSR then SPDR */

    DDRB = (1 << 3) | (1 << 5);                      /* SS an input (pulled up) */
    SPCR = 1 << SPE;                                 /* slave */
    SPDR = 0x5A;
    GPIOR0 = 1;                                      /* ready: the test sends a byte now */
    while (!(SPSR & (1 << SPIF))) {}
    uart_puts(" S ");
    uart_puthex(SPDR);
    uart_putc('\n');
    uart_flush();
    return 0;
}
