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
#define GPIOR0 REG8(0x3E)
#define TCCR0A REG8(0x44)
#define TCCR0B REG8(0x45)
#define TCNT0  REG8(0x46)
#define OCR0A  REG8(0x47)
#define OCR0B  REG8(0x48)
#define GPIOR1 REG8(0x4A)
#define GPIOR2 REG8(0x4B)
#define SMCR   REG8(0x53)
#define MCUSR  REG8(0x54)
#define MCUCR  REG8(0x55)
#define TIMSK0 REG8(0x6E)
#define TIMSK1 REG8(0x6F)
#define TIMSK2 REG8(0x70)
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

/* vectors */
#define TIMER0_COMPA_vect 14
#define TIMER0_OVF_vect   16
#define USART_RX_vect     18

#define ISR_(n) void __vector_##n(void) __attribute__((signal, used)); void __vector_##n(void)
#define ISR(n)  ISR_(n)

static inline void sei(void) { __asm__ volatile("sei" ::: "memory"); }
static inline void cli(void) { __asm__ volatile("cli" ::: "memory"); }
static inline void sleep_cpu(void) { __asm__ volatile("sleep" ::: "memory"); }

#endif
