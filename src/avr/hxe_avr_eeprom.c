/* hxe_avr_eeprom.c -- ATmega48/88/168/328 datasheet, section 8.4 (EEPROM
 * Data Memory). */
#include "hxe_avr_eeprom.h"

enum { R_EECR, R_EEDR, R_EEARL, R_EEARH };
enum { EERIE = 0x08, EEMPE = 0x04, EEPE = 0x02, EERE = 0x01 };

static void irqs(hxe_avr_eeprom *e) {
    hxe_avr_irq(e->cpu, e->vec, (e->eecr & EERIE) && !e->writing);
}

static void finish(hxe_avr_eeprom *e) {
    uint8_t *p = &e->mem[e->w_addr];
    uint8_t old = *p;
    switch (e->w_mode) {
    case 0: *p = e->w_data; break;              /* erase and write */
    case 1: *p = 0xFF; break;                   /* erase only */
    case 2: *p &= e->w_data; break;             /* write only: bits can only go to 0 */
    default: break;
    }
    if (*p != old) e->dirty = true;
    e->writes++;
    e->writing = false;
    e->eecr &= (uint8_t)~EEPE;
    irqs(e);
}

static void on_done(void *ctx, hxe_time when) { (void)when; finish(ctx); }

static uint8_t ee_read(void *dev, unsigned reg, const hxe_access *a) {
    hxe_avr_eeprom *e = dev;
    switch (reg) {
    case R_EECR: {
        uint8_t v = e->eecr & (uint8_t)~EEMPE;
        if (e->eempe_until && hxe_sched_now(e->sched) <= e->eempe_until) v |= EEMPE;
        if (e->writing) v |= EEPE;
        (void)a;
        return v;
    }
    case R_EEDR:  return e->eedr;
    case R_EEARL: return (uint8_t)e->eear;
    default:      return (uint8_t)(e->eear >> 8);
    }
}

static void ee_write(void *dev, unsigned reg, uint8_t v, const hxe_access *a) {
    hxe_avr_eeprom *e = dev;
    (void)a;
    hxe_time now = hxe_sched_now(e->sched);
    switch (reg) {
    case R_EECR: {
        bool armed = e->eempe_until && now <= e->eempe_until;
        e->eecr = (uint8_t)((e->eecr & EEPE) | (v & (0x30 | EERIE)));
        if (e->writing) { e->eecr &= (uint8_t)~0x30; e->eecr |= (uint8_t)(e->w_mode << 4); }   /* EEPM fixed meanwhile */
        if ((v & EEPE) && armed && !e->writing) {
            e->writing = true;
            e->w_addr = e->eear;
            e->w_data = e->eedr;
            e->w_mode = (v >> 4) & 3;
            e->eempe_until = 0;
            e->cpu->stall += 2;
            hxe_time len = e->w_mode == 0 ? HXE_US(3400) : HXE_US(1800);
            hxe_sched_at(e->sched, &e->done, now + len);
        } else if (v & EEMPE) {
            e->eempe_until = now + 4 * e->cpu->period;
        }
        if ((v & EERE) && !e->writing) {
            e->eedr = e->mem[e->eear];
            e->cpu->stall += 4;
        }
        break;
    }
    case R_EEDR: e->eedr = v; break;
    case R_EEARL: if (!e->writing) e->eear = (uint16_t)((e->eear & 0xFF00) | v) & (e->size - 1); break;
    default:      if (!e->writing) e->eear = (uint16_t)((e->eear & 0x00FF) | (v << 8)) & (e->size - 1); break;
    }
    irqs(e);
}

void hxe_avr_eeprom_reset(hxe_avr_eeprom *e) {
    if (e->writing) { hxe_sched_cancel(e->sched, &e->done); finish(e); }
    e->eecr = 0;
    e->eedr = 0;
    e->eear = 0;
    e->eempe_until = 0;
    irqs(e);
}

void hxe_avr_eeprom_init(hxe_avr_eeprom *e, hxe_avr *cpu, hxe_space *data, uint16_t eecr, int vec,
                         uint8_t *mem, uint16_t size) {
    *e = (hxe_avr_eeprom){ .cpu = cpu, .sched = cpu->sched, .vec = vec, .mem = mem, .size = size };
    hxe_event_init(&e->done, on_done, e);
    hxe_space_map_io(data, eecr + R_EECR,  "EECR",  ee_read, ee_write, e, R_EECR);
    hxe_space_map_io(data, eecr + R_EEDR,  "EEDR",  ee_read, ee_write, e, R_EEDR);
    hxe_space_map_io(data, eecr + R_EEARL, "EEARL", ee_read, ee_write, e, R_EEARL);
    hxe_space_map_io(data, eecr + R_EEARH, "EEARH", ee_read, ee_write, e, R_EEARH);
}
