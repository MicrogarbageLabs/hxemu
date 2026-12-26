/* fw/bme280.c -- a BME280 at 0x76 over TWI, the way a driver starts one:
 * check the chip ID, read the calibration, ask for one forced measurement
 * (x1 oversampling of all three), wait for it, read the data. Prints the
 * calibration and raw bytes in hex; the compensation is the host's (there's
 * no 32-bit multiply here without libgcc). */
#include "m328p.h"

static uint8_t twi(uint8_t cr) {
    TWCR = (uint8_t)(cr | (1 << TWINT) | (1 << TWEN));
    while (!(TWCR & (1 << TWINT))) {}
    return TWSR & 0xF8;
}
static void stop(void) {
    TWCR = (1 << TWINT) | (1 << TWEN) | (1 << TWSTO);
    while (TWCR & (1 << TWSTO)) {}
}
static void wr(uint8_t reg, uint8_t v) {
    twi(1 << TWSTA);
    TWDR = 0x76 << 1; twi(0);
    TWDR = reg; twi(0);
    TWDR = v; twi(0);
    stop();
}
static void rd(uint8_t reg, uint8_t *buf, uint8_t n) {
    twi(1 << TWSTA);
    TWDR = 0x76 << 1; twi(0);
    TWDR = reg; twi(0);
    twi(1 << TWSTA);
    TWDR = 0x76 << 1 | 1; twi(0);
    for (uint8_t i = 0; i < n; i++) { twi(i + 1 < n ? 1 << TWEA : 0); buf[i] = TWDR; }
    stop();
}
static void dump(const uint8_t *b, uint8_t n) { for (uint8_t i = 0; i < n; i++) uart_puthex(b[i]); }

int main(void) {
    uart_init();
    PORTC = (1 << 4) | (1 << 5);
    TWBR = 12;                                       /* 400 kHz */
    uint8_t b[26];
    rd(0xD0, b, 1);
    uart_puts("ID ");
    uart_puthex(b[0]);
    rd(0x88, b, 26);
    uart_puts("\nC1 ");
    dump(b, 26);
    rd(0xE1, b, 7);
    uart_puts("\nC2 ");
    dump(b, 7);
    wr(0xF2, 0x01);                                  /* humidity x1 (takes effect with ctrl_meas) */
    wr(0xF4, 0x25);                                  /* temperature x1, pressure x1, forced */
    uint8_t st;
    uint16_t polls = 0;
    do { rd(0xF3, &st, 1); polls++; } while (st & 0x08);
    rd(0xF7, b, 8);
    uart_puts("\nD ");
    dump(b, 8);
    uart_puts("\nP ");
    uart_putu(polls);
    uart_putc('\n');
    uart_flush();
    return 0;
}
