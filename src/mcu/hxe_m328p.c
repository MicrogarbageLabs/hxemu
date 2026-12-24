/* hxe_m328p.c -- the ATmega328P's memory map and peripherals. Addresses are
 * the data-space ones from the datasheet's Register Summary. */
#include "hxe_m328p.h"
#include "core/hxe_log.h"

#include <stdlib.h>
#include <string.h>

static const struct { uint16_t addr; const char *name; const char *unit; } regs[] = {
    { 0x23, "PINB", 0 }, { 0x24, "DDRB", 0 }, { 0x25, "PORTB", 0 },
    { 0x26, "PINC", 0 }, { 0x27, "DDRC", 0 }, { 0x28, "PORTC", 0 },
    { 0x29, "PIND", 0 }, { 0x2A, "DDRD", 0 }, { 0x2B, "PORTD", 0 },
    { 0x35, "TIFR0", 0 }, { 0x36, "TIFR1", 0 }, { 0x37, "TIFR2", 0 },
    { 0x3B, "PCIFR", "pin-change interrupts" }, { 0x3C, "EIFR", "external interrupts" },
    { 0x3D, "EIMSK", "external interrupts" }, { 0x3E, "GPIOR0", 0 },
    { 0x3F, "EECR", "the EEPROM" }, { 0x40, "EEDR", "the EEPROM" }, { 0x41, "EEARL", "the EEPROM" },
    { 0x42, "EEARH", "the EEPROM" }, { 0x43, "GTCCR", "the prescaler reset" },
    { 0x44, "TCCR0A", 0 }, { 0x45, "TCCR0B", 0 }, { 0x46, "TCNT0", 0 }, { 0x47, "OCR0A", 0 }, { 0x48, "OCR0B", 0 },
    { 0x4A, "GPIOR1", 0 }, { 0x4B, "GPIOR2", 0 },
    { 0x4C, "SPCR", "SPI" }, { 0x4D, "SPSR", "SPI" }, { 0x4E, "SPDR", "SPI" },
    { 0x50, "ACSR", "the analog comparator" }, { 0x53, "SMCR", 0 }, { 0x54, "MCUSR", 0 }, { 0x55, "MCUCR", 0 },
    { 0x57, "SPMCSR", "self-programming" }, { 0x5D, "SPL", 0 }, { 0x5E, "SPH", 0 }, { 0x5F, "SREG", 0 },
    { 0x60, "WDTCSR", "the watchdog" }, { 0x61, "CLKPR", "the clock prescaler" },
    { 0x64, "PRR", "power reduction" }, { 0x66, "OSCCAL", 0 },
    { 0x68, "PCICR", "pin-change interrupts" }, { 0x69, "EICRA", "external interrupts" },
    { 0x6B, "PCMSK0", "pin-change interrupts" }, { 0x6C, "PCMSK1", "pin-change interrupts" },
    { 0x6D, "PCMSK2", "pin-change interrupts" },
    { 0x6E, "TIMSK0", 0 }, { 0x6F, "TIMSK1", 0 }, { 0x70, "TIMSK2", 0 },
    { 0x78, "ADCL", "the ADC" }, { 0x79, "ADCH", "the ADC" }, { 0x7A, "ADCSRA", "the ADC" },
    { 0x7B, "ADCSRB", "the ADC" }, { 0x7C, "ADMUX", "the ADC" }, { 0x7E, "DIDR0", "the ADC" },
    { 0x7F, "DIDR1", "the analog comparator" },
    { 0x80, "TCCR1A", 0 }, { 0x81, "TCCR1B", 0 }, { 0x82, "TCCR1C", 0 },
    { 0x84, "TCNT1L", 0 }, { 0x85, "TCNT1H", 0 }, { 0x86, "ICR1L", 0 },
    { 0x87, "ICR1H", 0 }, { 0x88, "OCR1AL", 0 }, { 0x89, "OCR1AH", 0 },
    { 0x8A, "OCR1BL", 0 }, { 0x8B, "OCR1BH", 0 },
    { 0xB0, "TCCR2A", 0 }, { 0xB1, "TCCR2B", 0 }, { 0xB2, "TCNT2", 0 },
    { 0xB3, "OCR2A", 0 }, { 0xB4, "OCR2B", 0 }, { 0xB6, "ASSR", "Timer2's asynchronous mode" },
    { 0xB8, "TWBR", "TWI" }, { 0xB9, "TWSR", "TWI" }, { 0xBA, "TWAR", "TWI" }, { 0xBB, "TWDR", "TWI" },
    { 0xBC, "TWCR", "TWI" }, { 0xBD, "TWAMR", "TWI" },
    { 0xC0, "UCSR0A", 0 }, { 0xC1, "UCSR0B", 0 }, { 0xC2, "UCSR0C", 0 },
    { 0xC4, "UBRR0L", 0 }, { 0xC5, "UBRR0H", 0 }, { 0xC6, "UDR0", 0 },
};

const char *hxe_m328p_reg_name(uint16_t addr) {
    for (size_t i = 0; i < sizeof regs / sizeof regs[0]; i++) if (regs[i].addr == addr) return regs[i].name;
    return NULL;
}

/* ---- registers of peripherals not modelled yet: they keep what's written ---- */

static void report(hxe_m328p *m, uint16_t addr, const char *unit, const hxe_access *a) {
    if (m->reported[addr >> 3] & (1u << (addr & 7))) return;
    m->reported[addr >> 3] |= (uint8_t)(1u << (addr & 7));
    hxe_log(HXE_WARN, "atmega328p: %s (0x%02X), touched at 0x%04X: %s isn't modelled yet; the register keeps what's written",
            hxe_m328p_reg_name(addr), addr, (unsigned)a->pc, unit);
}

static uint8_t store_read(void *dev, unsigned reg, const hxe_access *a) {
    hxe_m328p *m = dev;
    if (!a->debug) {
        for (size_t i = 0; i < sizeof regs / sizeof regs[0]; i++)
            if (regs[i].addr == reg && regs[i].unit) { report(m, (uint16_t)reg, regs[i].unit, a); break; }
    }
    return m->store[reg];
}

static void store_write(void *dev, unsigned reg, uint8_t v, const hxe_access *a) {
    hxe_m328p *m = dev;
    for (size_t i = 0; i < sizeof regs / sizeof regs[0]; i++)
        if (regs[i].addr == reg && regs[i].unit) { report(m, (uint16_t)reg, regs[i].unit, a); break; }
    m->store[reg] = v;
}

static void unmapped(void *ctx, hxe_space *s, uint32_t addr, bool write, uint8_t v, const hxe_access *a) {
    hxe_m328p *m = ctx;
    (void)s; (void)v;
    if (addr < 0x900) {
        if (m->reported[addr >> 3] & (1u << (addr & 7))) return;
        m->reported[addr >> 3] |= (uint8_t)(1u << (addr & 7));
    }
    hxe_log(HXE_WARN, "atmega328p: %s 0x%04X at 0x%04X: nothing is there", write ? "write to" : "read from",
            (unsigned)addr, (unsigned)a->pc);
}

/* ---- SMCR, MCUCR, MCUSR ---- */

enum { R_SMCR = 0x53, R_MCUSR = 0x54, R_MCUCR = 0x55 };

static uint8_t sys_read(void *dev, unsigned reg, const hxe_access *a) {
    hxe_m328p *m = dev;
    (void)a;
    switch (reg) {
    case R_SMCR:  return m->smcr;
    case R_MCUSR: return m->mcusr;
    default:      return m->mcucr;
    }
}

static void sys_write(void *dev, unsigned reg, uint8_t v, const hxe_access *a) {
    hxe_m328p *m = dev;
    (void)a;
    switch (reg) {
    case R_SMCR: m->smcr = v & 0x0F; break;
    case R_MCUSR: m->mcusr &= v; break;                 /* flags clear by writing 0 */
    default: {
        m->mcucr = v & 0x73;
        bool pud = v & 0x10;
        if (pud != m->pud) {
            m->pud = pud;
            hxe_avr_port_refresh_all(&m->portb);
            hxe_avr_port_refresh_all(&m->portc);
            hxe_avr_port_refresh_all(&m->portd);
        }
    }
    }
}

static bool on_sleep(void *ctx, hxe_avr *c) {
    (void)c;
    hxe_m328p *m = ctx;
    return m->smcr & 1;                                 /* SE; every mode acts as idle for now */
}

static void on_ack(void *ctx, hxe_avr *c, int vec) {
    (void)c;
    hxe_m328p *m = ctx;
    hxe_avr_timer_ack(&m->timer0, vec);
    hxe_avr_timer_ack(&m->timer1, vec);
    hxe_avr_timer_ack(&m->timer2, vec);
    hxe_avr_usart_ack(&m->usart0, vec);
}

hxe_m328p *hxe_m328p_create(hxe_sched *s, uint64_t hz) {
    hxe_m328p *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->sched = s;
    memset(m->flash, 0xFF, sizeof m->flash);            /* erased flash */
    memset(m->eeprom, 0xFF, sizeof m->eeprom);
    hxe_space_init(&m->data, "data", 0x900);
    m->data.unmapped = unmapped;
    m->data.unmapped_ctx = m;
    hxe_space_map_ram(&m->data, 0x100, HXE_M328P_SRAM, m->sram);
    for (size_t i = 0; i < sizeof regs / sizeof regs[0]; i++)
        hxe_space_map_io(&m->data, regs[i].addr, regs[i].name, store_read, store_write, m, regs[i].addr);

    hxe_avr_init(&m->cpu, &hxe_avr_avr5, m->flash, sizeof m->flash, &m->data, HXE_M328P_RAMEND, s, hz);
    m->cpu.hooks = (hxe_avr_hooks){ .sleep = on_sleep, .irq_ack = on_ack, .ctx = m };

    hxe_avr_port_init(&m->portb, 'B', &m->data, 0x23, s, &m->pud);
    hxe_avr_port_init(&m->portc, 'C', &m->data, 0x26, s, &m->pud);
    hxe_avr_port_init(&m->portd, 'D', &m->data, 0x29, s, &m->pud);
    hxe_avr_timer8_init(&m->timer0, 0, &m->cpu, &m->data, 0x35, 0x44, 0x6E, hxe_avr_t0_prescale,
                        HXE_M328P_TIMER0_COMPA, HXE_M328P_TIMER0_COMPB, HXE_M328P_TIMER0_OVF,
                        &m->portd, 6, &m->portd, 5);    /* OC0A = PD6, OC0B = PD5 */
    hxe_avr_timer16_init(&m->timer1, 1, &m->cpu, &m->data, 0x36, 0x80, 0x6F, hxe_avr_t0_prescale,
                         HXE_M328P_TIMER1_CAPT, HXE_M328P_TIMER1_COMPA, HXE_M328P_TIMER1_COMPB, HXE_M328P_TIMER1_OVF,
                         &m->portb, 1, &m->portb, 2);   /* OC1A = PB1, OC1B = PB2 */
    hxe_avr_timer8_init(&m->timer2, 2, &m->cpu, &m->data, 0x37, 0xB0, 0x70, hxe_avr_t2_prescale,
                        HXE_M328P_TIMER2_COMPA, HXE_M328P_TIMER2_COMPB, HXE_M328P_TIMER2_OVF,
                        &m->portb, 3, &m->portd, 3);    /* OC2A = PB3, OC2B = PD3 */
    hxe_avr_usart_init(&m->usart0, "USART0", &m->cpu, &m->data, 0xC0,
                       HXE_M328P_USART_RX, HXE_M328P_USART_UDRE, HXE_M328P_USART_TX);
    hxe_space_map_io(&m->data, R_SMCR, "SMCR", sys_read, sys_write, m, R_SMCR);
    hxe_space_map_io(&m->data, R_MCUSR, "MCUSR", sys_read, sys_write, m, R_MCUSR);
    hxe_space_map_io(&m->data, R_MCUCR, "MCUCR", sys_read, sys_write, m, R_MCUCR);
    m->mcusr = 0x01;                                    /* PORF: a power-on reset */
    m->store[0x66] = 0x80;                              /* OSCCAL: a typical factory value */
    return m;
}

void hxe_m328p_reset(hxe_m328p *m) {
    hxe_avr_reset(&m->cpu, HXE_M328P_RAMEND);
}

void hxe_m328p_destroy(hxe_m328p *m) {
    if (!m) return;
    hxe_sched_cancel(m->sched, &m->timer0.ev);
    hxe_sched_cancel(m->sched, &m->timer1.ev);
    hxe_sched_cancel(m->sched, &m->timer2.ev);
    hxe_sched_cancel(m->sched, &m->usart0.tx_done);
    free(m->cpu.bp);
    free(m->cpu.shadow);
    hxe_space_free(&m->data);
    free(m);
}

hxe_net *hxe_m328p_pin(hxe_m328p *m, const char *name) {
    if (!name || !name[0]) return NULL;
    if (name[0] == 'P' && name[1] >= 'B' && name[1] <= 'D' && name[2] >= '0' && name[2] <= '7' && !name[3]) {
        hxe_avr_port *p = name[1] == 'B' ? &m->portb : name[1] == 'C' ? &m->portc : &m->portd;
        return &p->net[name[2] - '0'];
    }
    /* the Uno's names: D0-D7 are PD0-PD7, D8-D13 are PB0-PB5, A0-A5 are PC0-PC5 */
    char *end;
    if (name[0] == 'D') {
        long n = strtol(name + 1, &end, 10);
        if (*end || end == name + 1) return NULL;
        if (n >= 0 && n <= 7) return &m->portd.net[n];
        if (n >= 8 && n <= 13) return &m->portb.net[n - 8];
    }
    if (name[0] == 'A') {
        long n = strtol(name + 1, &end, 10);
        if (*end || end == name + 1) return NULL;
        if (n >= 0 && n <= 5) return &m->portc.net[n];
    }
    return NULL;
}
