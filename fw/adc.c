/* fw/adc.c -- the ADC: single conversions of A0 (the test sets 2.5 V), A1 (a
 * pulled-up digital input, so AVcc), the 1.1 V bandgap and the temperature
 * sensor, an 8-bit left-adjusted read, then free running and Timer1
 * compare B auto-triggered conversions counted in the ADC interrupt. PB5 is
 * high during the first conversion; the interrupt toggles PB4 (free running)
 * or PB3 (Timer1). Results go out on the UART. */
#include "m328p.h"

static volatile uint8_t count, mode;

ISR(ADC_vect) {
    (void)ADCL; (void)ADCH;
    if (mode == 0) PINB = 1 << 4;
    else { PINB = 1 << 3; TIFR1 = 1 << OCF1B; }   /* OCF1B must fall for the next trigger */
    if (++count == 5) ADCSRA &= (uint8_t)~((1 << ADATE) | (1 << ADIE));
}

static unsigned convert(uint8_t admux) {
    ADMUX = admux;
    ADCSRA |= 1 << ADSC;
    while (ADCSRA & (1 << ADSC)) {}
    unsigned lo = ADCL;                   /* ADCL first: it holds ADCH */
    return lo | (unsigned)ADCH << 8;
}

static void report(const char *name, unsigned v) { uart_puts(name); uart_putu(v); uart_putc(' '); }

int main(void) {
    uart_init();
    DDRB = (1 << 5) | (1 << 4) | (1 << 3);
    PORTC = 1 << 1;                                  /* A1: pull-up */
    ADCSRA = (1 << ADEN) | 7;                        /* fosc/128: 125 kHz */
    PORTB |= 1 << 5;
    unsigned a0 = convert(1 << REFS0 | 0);           /* the first: 25 ADC clocks */
    PORTB &= (uint8_t)~(1 << 5);
    report("A0=", a0);
    report("A1=", convert(1 << REFS0 | 1));
    report("BG=", convert(1 << REFS0 | 14));
    report("T=", convert(3 << REFS0 | 8));           /* the 1.1 V reference */
    ADMUX = 1 << REFS0 | 1 << ADLAR | 0;
    ADCSRA |= 1 << ADSC;
    while (ADCSRA & (1 << ADSC)) {}
    report("L=", ADCH);

    sei();
    mode = 0; count = 0;                             /* free running */
    ADMUX = 1 << REFS0;
    ADCSRB = 0;
    ADCSRA = (1 << ADEN) | (1 << ADSC) | (1 << ADATE) | (1 << ADIF) | (1 << ADIE) | 7;
    while (count < 5) {}
    while (ADCSRA & (1 << ADSC)) {}                  /* the conversion running when ADATE cleared */
    report("F=", count);

    mode = 1; count = 0;                             /* Timer1 compare B, every 200 us (a conversion takes 108) */
    ADCSRB = 5;
    ADCSRA = (1 << ADEN) | (1 << ADATE) | (1 << ADIF) | (1 << ADIE) | 7;
    OCR1AH = 1; OCR1AL = 0x8F;                       /* 399 */
    OCR1BH = 0; OCR1BL = 200;
    TIFR1 = 0xFF;
    TCCR1A = 0;
    TCCR1B = (1 << WGM12) | 2;                       /* CTC, /8: 3200 cycles */
    while (count < 5) {}
    TCCR1B = 0;
    report("T1=", count);
    uart_putc('\n');
    uart_flush();
    return 0;
}
