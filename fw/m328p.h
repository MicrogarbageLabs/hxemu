/* fw/m328p.h -- the ATmega328P's registers for the test firmware (no
 * avr-libc): data-space addresses from the datasheet's Register Summary. */
#ifndef FW_M328P_H
#define FW_M328P_H

#include <stdint.h>

#define REG8(a) (*(volatile uint8_t *)(a))

#define PINB   REG8(0x23)
#define DDRB   REG8(0x24)
#define PORTB  REG8(0x25)
#define PINC   REG8(0x26)
#define DDRC   REG8(0x27)
#define PORTC  REG8(0x28)
#define PIND   REG8(0x29)
#define DDRD   REG8(0x2A)
#define PORTD  REG8(0x2B)
#define TIFR0  REG8(0x35)
#define TIFR1  REG8(0x36)
#define TIFR2  REG8(0x37)
#define PCIFR  REG8(0x3B)
#define EIFR   REG8(0x3C)
#define EIMSK  REG8(0x3D)
#define GPIOR0 REG8(0x3E)
#define EECR   REG8(0x3F)
#define EEDR   REG8(0x40)
#define EEARL  REG8(0x41)
#define EEARH  REG8(0x42)
#define TCCR0A REG8(0x44)
#define TCCR0B REG8(0x45)
#define TCNT0  REG8(0x46)
#define OCR0A  REG8(0x47)
#define OCR0B  REG8(0x48)
#define GPIOR1 REG8(0x4A)
#define GPIOR2 REG8(0x4B)
#define SPCR   REG8(0x4C)
#define SPSR   REG8(0x4D)
#define SPDR   REG8(0x4E)
#define SMCR   REG8(0x53)
#define MCUSR  REG8(0x54)
#define MCUCR  REG8(0x55)
#define WDTCSR REG8(0x60)
#define PCICR  REG8(0x68)
#define EICRA  REG8(0x69)
#define PCMSK0 REG8(0x6B)
#define PCMSK1 REG8(0x6C)
#define PCMSK2 REG8(0x6D)
#define TIMSK0 REG8(0x6E)
#define TIMSK1 REG8(0x6F)
#define TIMSK2 REG8(0x70)
#define ADCL   REG8(0x78)
#define ADCH   REG8(0x79)
#define ADCSRA REG8(0x7A)
#define ADCSRB REG8(0x7B)
#define ADMUX  REG8(0x7C)
#define DIDR0  REG8(0x7E)
#define TCCR1A REG8(0x80)
#define TCCR1B REG8(0x81)
#define TCCR1C REG8(0x82)
#define TCNT1L REG8(0x84)
#define TCNT1H REG8(0x85)
#define ICR1L  REG8(0x86)
#define ICR1H  REG8(0x87)
#define OCR1AL REG8(0x88)
#define OCR1AH REG8(0x89)
#define OCR1BL REG8(0x8A)
#define OCR1BH REG8(0x8B)
#define TCCR2A REG8(0xB0)
#define TCCR2B REG8(0xB1)
#define TCNT2  REG8(0xB2)
#define OCR2A  REG8(0xB3)
#define OCR2B  REG8(0xB4)
#define TWBR   REG8(0xB8)
#define TWSR   REG8(0xB9)
#define TWAR   REG8(0xBA)
#define TWDR   REG8(0xBB)
#define TWCR   REG8(0xBC)
#define UCSR0A REG8(0xC0)
#define UCSR0B REG8(0xC1)
#define UCSR0C REG8(0xC2)
#define UBRR0L REG8(0xC4)
#define UBRR0H REG8(0xC5)
#define UDR0   REG8(0xC6)

/* bits */
#define TOV0   0
#define OCF0A  1
#define UDRE0  5
#define TXC0   6
#define RXC0   7
#define U2X0   1
#define TXEN0  3
#define RXEN0  4
#define RXCIE0 7
#define SPIF   7
#define WCOL   6
#define SPE    6
#define MSTR   4
#define ADEN   7
#define ADSC   6
#define ADATE  5
#define ADIF   4
#define ADIE   3
#define ADLAR  5
#define REFS0  6
#define OCF1B  2
#define WGM12  3
#define TWINT  7
#define TWEA   6
#define TWSTA  5
#define TWSTO  4
#define TWEN   2
#define WDIF   7
#define WDIE   6
#define WDCE   4
#define WDE    3
#define EERIE  3
#define EEMPE  2
#define EEPE   1
#define EERE   0

/* vectors */
#define INT0_vect         1
#define INT1_vect         2
#define PCINT0_vect       3
#define WDT_vect          6
#define TIMER2_COMPA_vect 7
#define TIMER0_COMPA_vect 14
#define TIMER0_OVF_vect   16
#define USART_RX_vect     18
#define ADC_vect          21
#define EE_READY_vect     22

#define ISR_(n) void __vector_##n(void) __attribute__((signal, used)); void __vector_##n(void)
#define ISR(n)  ISR_(n)

static inline void sei(void) { __asm__ volatile("sei" ::: "memory"); }
static inline void cli(void) { __asm__ volatile("cli" ::: "memory"); }
static inline void wdr(void) { __asm__ volatile("wdr" ::: "memory"); }
static inline void sleep_cpu(void) { __asm__ volatile("sleep" ::: "memory"); }

/* USART0 at 1 Mbaud (16 MHz, U2X, UBRR 1: exact), transmit only */
static inline void uart_init(void) { UBRR0H = 0; UBRR0L = 1; UCSR0A = 1 << U2X0; UCSR0B = 1 << TXEN0; }
static inline void uart_putc(char c) {
    while (!(UCSR0A & (1 << UDRE0))) {}
    UCSR0A = (1 << TXC0) | (1 << U2X0);          /* TXC0 then means this byte is out */
    UDR0 = (uint8_t)c;
}
static inline void uart_puts(const char *s) { while (*s) uart_putc(*s++); }
static inline void uart_putu(unsigned v) {             /* no division: there's no libgcc */
    static const unsigned p10[] = { 10000, 1000, 100, 10, 1 };
    int started = 0;
    for (int i = 0; i < 5; i++) {
        char d = '0';
        while (v >= p10[i]) { v -= p10[i]; d++; }
        if (d != '0' || started || i == 4) { uart_putc(d); started = 1; }
    }
}
static inline void uart_puthex(uint8_t v) {
    uart_putc("0123456789ABCDEF"[v >> 4]);
    uart_putc("0123456789ABCDEF"[v & 15]);
}
static inline void uart_flush(void) { while (!(UCSR0A & (1 << TXC0))) {} }

#endif
