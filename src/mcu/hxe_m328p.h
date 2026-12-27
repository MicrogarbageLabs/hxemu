/* hxe_m328p.h -- the ATmega328P (the Arduino Uno's chip): an AVR5 core, 32 KB
 * of flash, 2 KB of SRAM, 1 KB of EEPROM, and its peripherals.
 *
 * Modelled so far: ports B, C and D; external and pin-change interrupts;
 * Timer0, Timer1 and Timer2 (synchronous; Timer2's 32 kHz crystal mode and
 * Timer1's input capture pin not yet); USART0; SPI; TWI as master; the ADC;
 * the watchdog; the EEPROM; resets (power-on, external, watchdog); the
 * fuses that change behaviour (BOOTRST and BOOTSZ: where reset starts;
 * WDTON; IVSEL in MCUCR to move the vectors); sleep
 * (every mode acts as idle); MCUCR.PUD; the general-purpose I/O registers. The other
 * peripherals' registers exist and keep what is written, and the first access
 * to each says that peripheral isn't modelled yet, so firmware runs and the
 * gap is visible. An address with no register behind it is reported too. */
#ifndef HXE_M328P_H
#define HXE_M328P_H

#include "avr/hxe_avr.h"
#include "avr/hxe_avr_adc.h"
#include "avr/hxe_avr_eeprom.h"
#include "avr/hxe_avr_exint.h"
#include "avr/hxe_avr_port.h"
#include "avr/hxe_avr_spi.h"
#include "avr/hxe_avr_twi.h"
#include "avr/hxe_avr_timer.h"
#include "avr/hxe_avr_usart.h"
#include "avr/hxe_avr_wdt.h"

#define HXE_M328P_FLASH  32768
#define HXE_M328P_SRAM   2048
#define HXE_M328P_EEPROM 1024
#define HXE_M328P_RAMEND 0x08FF

/* vectors */
enum { HXE_M328P_INT0 = 1, HXE_M328P_INT1, HXE_M328P_PCINT0, HXE_M328P_PCINT1, HXE_M328P_PCINT2,
       HXE_M328P_WDT, HXE_M328P_TIMER2_COMPA, HXE_M328P_TIMER2_COMPB, HXE_M328P_TIMER2_OVF,
       HXE_M328P_TIMER1_CAPT, HXE_M328P_TIMER1_COMPA, HXE_M328P_TIMER1_COMPB, HXE_M328P_TIMER1_OVF,
       HXE_M328P_TIMER0_COMPA, HXE_M328P_TIMER0_COMPB, HXE_M328P_TIMER0_OVF, HXE_M328P_SPI_STC,
       HXE_M328P_USART_RX, HXE_M328P_USART_UDRE, HXE_M328P_USART_TX, HXE_M328P_ADC,
       HXE_M328P_EE_READY, HXE_M328P_ANALOG_COMP, HXE_M328P_TWI, HXE_M328P_SPM_READY };

typedef struct hxe_m328p {
    hxe_sched     *sched;
    hxe_space      data;
    hxe_avr        cpu;
    uint8_t        flash[HXE_M328P_FLASH];
    uint8_t        sram[HXE_M328P_SRAM];
    uint8_t        eeprom[HXE_M328P_EEPROM];
    hxe_avr_port   portb, portc, portd;
    hxe_avr_timer  timer0, timer1, timer2;
    hxe_avr_usart  usart0;
    hxe_avr_exint  exint;
    hxe_avr_adc    adc;
    hxe_avr_spi    spi;            /* devices go on spi.bus */
    hxe_avr_twi    twi;            /* devices go on twi.bus */
    hxe_avr_wdt    wdt;
    hxe_avr_eeprom ee;             /* over eeprom[] */
    bool           pud;
    uint8_t        smcr, mcucr, mcusr;
    uint8_t        lfuse, hfuse, efuse; /* the fuses: set them, then hxe_m328p_reset (power-on) */
    hxe_time       ivce_until;          /* MCUCR's IVCE window */
    uint8_t        store[0x100];     /* registers of peripherals not modelled yet */
    uint8_t        reported[0x900 / 8];
} hxe_m328p;

hxe_m328p *hxe_m328p_create(hxe_sched *s, uint64_t hz);
void       hxe_m328p_destroy(hxe_m328p *m);
/* MCUSR's reset flags */
enum { HXE_M328P_PORF = 1, HXE_M328P_EXTRF = 2, HXE_M328P_BORF = 4, HXE_M328P_WDRF = 8 };
/* a reset: every register to its reset value and the CPU to address 0, with
 * cause's flag set in MCUSR (power-on clears the others). SRAM, the EEPROM, the
 * pins' wiring and the devices on the buses stay. The fuses' start-up delay
 * isn't applied: the CPU starts at once. */
void       hxe_m328p_reset(hxe_m328p *m, uint8_t cause);
/* a pin by its name: "PB5", or the Arduino Uno's "D13", "A0" */
hxe_net   *hxe_m328p_pin(hxe_m328p *m, const char *name);
const char *hxe_m328p_reg_name(uint16_t addr);  /* NULL if none */
/* the boot section's start in words, from the high fuse's BOOTSZ: 0x3F00
 * (256 words) to 0x3800 (2048 words) */
uint32_t   hxe_m328p_boot_start(const hxe_m328p *m);

#endif
