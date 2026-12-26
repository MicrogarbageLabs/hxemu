/* fw/wdt.c -- the watchdog. First boot (MCUSR shows power-on): turn on the
 * watchdog's reset mode and stop feeding it, so it resets the chip after
 * 16 ms. Second boot (MCUSR shows WDRF): show that the watchdog can't be
 * turned off while WDRF is set, clear WDRF and turn it off; count three
 * interrupts in interrupt mode (PB5 toggles at each, 16 ms apart); then feed
 * a 32 ms watchdog every 10 ms for 100 ms, which must not reset. */
#include "m328p.h"

static volatile uint8_t irqs;
ISR(WDT_vect) { PINB = 1 << 5; irqs++; }

static void wdt_set(uint8_t v) {          /* the timed sequence */
    cli();
    wdr();
    WDTCSR = (1 << WDCE) | (1 << WDE);
    WDTCSR = v;
}

static void wait_10ms(void) {             /* Timer1 at fosc/1024: 156 ticks of 64 us */
    TCCR1B = 0; TCNT1H = 0; TCNT1L = 0;
    TCCR1B = 5;
    while (TCNT1L < 156 && !TCNT1H) {}
}

int main(void) {
    uint8_t why = MCUSR;
    uart_init();
    DDRB = 1 << 5;
    uart_putc('R');
    uart_puthex(why);
    uart_putc(' ');
    if (!(why & (1 << 3))) {
        uart_flush();
        WDTCSR = 1 << WDE;                 /* enabling needs no sequence: 16 ms, reset */
        for (;;) {}
    }
    wdt_set(0);                            /* refused: WDRF holds WDE */
    uart_puthex(WDTCSR & 0x3F);
    uart_putc(' ');
    MCUSR = 0;
    wdt_set(0);
    uart_puthex(WDTCSR & 0x3F);

    irqs = 0;
    wdt_set(1 << WDIE);                    /* interrupt mode, 16 ms */
    sei();
    while (irqs < 3) {}
    wdt_set(0);
    uart_puts(" I");
    uart_putu(irqs);

    wdt_set((1 << WDE) | 1);               /* reset mode, 32 ms */
    for (int i = 0; i < 10; i++) { wait_10ms(); wdr(); }
    wdt_set(0);
    uart_puts(" W\n");
    uart_flush();
    return 0;
}
