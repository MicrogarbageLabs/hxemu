/* fw/twi.c -- TWI as master at 100 kHz, register-style accesses to a device
 * at 0x76: reads register 0xD0, writes 0xF4 and 0xF5, reads them back; then
 * addresses 0x50, where nothing answers. Status codes and data go out on the
 * UART. */
#include "m328p.h"

static uint8_t twi(uint8_t cr) {
    TWCR = (uint8_t)(cr | (1 << TWINT) | (1 << TWEN));
    while (!(TWCR & (1 << TWINT))) {}
    return TWSR & 0xF8;
}
static uint8_t start(void) { return twi(1 << TWSTA); }
static uint8_t send(uint8_t v) { TWDR = v; return twi(0); }
static void stop(void) {
    TWCR = (1 << TWINT) | (1 << TWEN) | (1 << TWSTO);
    while (TWCR & (1 << TWSTO)) {}
}

static int expect(uint8_t got, uint8_t want) {
    if (got == want) return 1;
    uart_puts("!"); uart_puthex(got); uart_putc(' ');
    return 0;
}

int main(void) {
    uart_init();
    PORTC = (1 << 4) | (1 << 5);                     /* SDA, SCL: internal pull-ups */
    TWBR = 72;                                       /* 16 MHz / (16 + 144) = 100 kHz */
    TWSR = 0;

    expect(start(), 0x08);
    expect(send(0x76 << 1), 0x18);
    expect(send(0xD0), 0x28);
    expect(start(), 0x10);                           /* repeated START */
    if (expect(send(0x76 << 1 | 1), 0x40)) {
        expect(twi(0), 0x58);                        /* one byte, NACK */
        uart_puts("ID ");
        uart_puthex(TWDR);
    }
    stop();

    expect(start(), 0x08);
    expect(send(0x76 << 1), 0x18);
    expect(send(0xF4), 0x28);
    expect(send(0x27), 0x28);
    expect(send(0xA0), 0x28);
    stop();
    expect(start(), 0x08);
    expect(send(0x76 << 1), 0x18);
    expect(send(0xF4), 0x28);
    expect(start(), 0x10);
    uint8_t a = 0, b = 0;
    if (expect(send(0x76 << 1 | 1), 0x40)) {         /* NACKed: only START or STOP may follow */
        expect(twi(1 << TWEA), 0x50);
        a = TWDR;
        expect(twi(0), 0x58);
        b = TWDR;
    }
    stop();
    uart_puts(" RD ");
    uart_puthex(a);
    uart_puthex(b);

    expect(start(), 0x08);
    uart_puts(" NACK ");
    uart_puthex(send(0x50 << 1));
    stop();
    uart_putc('\n');
    uart_flush();
    return 0;
}
