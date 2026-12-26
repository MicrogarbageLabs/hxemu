/* fw/eeprom.c -- the EEPROM: reads a boot counter at address 0, prints it and
 * writes it back plus one (PB5 is high while the 3.4 ms write runs); erases
 * address 4 and writes it twice in write-only mode (0x0F then 0xF0: bits only
 * clear, so 0x00); then counts EE_READY interrupts. */
#include "m328p.h"

static volatile uint8_t ready;
ISR(EE_READY_vect) { ready++; EECR &= (uint8_t)~(1 << EERIE); }

static uint8_t ee_read(uint16_t a) {
    while (EECR & (1 << EEPE)) {}
    EEARH = (uint8_t)(a >> 8);
    EEARL = (uint8_t)a;
    EECR |= 1 << EERE;
    return EEDR;
}

static void ee_write(uint16_t a, uint8_t v, uint8_t mode) {   /* mode: EEPM, 0 erase and write, 1 erase, 2 write */
    while (EECR & (1 << EEPE)) {}
    EEARH = (uint8_t)(a >> 8);
    EEARL = (uint8_t)a;
    EEDR = v;
    EECR = (uint8_t)(mode << 4 | 1 << EEMPE);
    EECR |= 1 << EEPE;
}

int main(void) {
    uart_init();
    DDRB = 1 << 5;
    uint8_t c = ee_read(0);
    uart_puts("C ");
    uart_puthex(c);
    PORTB = 1 << 5;
    ee_write(0, (uint8_t)(c + 1), 0);
    while (EECR & (1 << EEPE)) {}
    PORTB = 0;
    ee_write(4, 0, 1);
    uart_puts(" E ");
    uart_puthex(ee_read(4));
    ee_write(4, 0x0F, 2);
    ee_write(4, 0xF0, 2);
    uart_putc(' ');
    uart_puthex(ee_read(4));
    sei();
    EECR |= 1 << EERIE;
    while (!ready) {}
    uart_puts(" R");
    uart_putu(ready);
    uart_putc('\n');
    uart_flush();
    return 0;
}
