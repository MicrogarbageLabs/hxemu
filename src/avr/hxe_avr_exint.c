/* hxe_avr_exint.c -- ATmega48/88/168/328 datasheet, chapter 13 (External
 * Interrupts). */
#include "hxe_avr_exint.h"

enum { R_EICRA, R_EIMSK, R_EIFR, R_PCICR, R_PCIFR, R_PCMSK0, R_PCMSK1, R_PCMSK2 };

static int int_level(const hxe_avr_exint *x, int n) {
    return hxe_net_bit(&x->intport[n]->net[x->intbit[n]]);
}

static void irqs(hxe_avr_exint *x) {
    for (int n = 0; n < 2; n++) {
        bool on = x->eimsk & (1u << n);
        bool level_mode = ((x->eicra >> (2 * n)) & 3) == 0;
        bool raised = level_mode ? on && !int_level(x, n) : on && (x->eifr & (1u << n));
        hxe_avr_irq(x->cpu, x->vec_int0 + n, raised);
    }
    for (int g = 0; g < 3; g++)
        hxe_avr_irq(x->cpu, x->vec_pcint0 + g, (x->pcicr & x->pcifr) & (1u << g));
}

static void set_intf(hxe_avr_exint *x, int n, hxe_time t) {
    bool was = x->eifr & (1u << n);
    x->eifr |= (uint8_t)(1u << n);
    if (n == 0 && !was && x->on_int0) x->on_int0(x->on_int0_ctx, t);
}

static void on_change(void *ctx, hxe_avr_port *p, int bit, int level, hxe_time t) {
    hxe_avr_exint *x = ctx;
    uint8_t m = (uint8_t)(1u << bit);
    for (int g = 0; g < 3; g++) {
        if (x->pcport[g] != p) continue;
        bool was = x->last[g] & m;
        if (was == (bool)level) return;             /* 0 to floating and back: no digital change */
        x->last[g] ^= m;
        if (x->pcmsk[g] & m) x->pcifr |= (uint8_t)(1u << g);   /* flags set even while PCIEn is off */
    }
    for (int n = 0; n < 2; n++) {
        if (x->intport[n] != p || x->intbit[n] != bit) continue;
        switch ((x->eicra >> (2 * n)) & 3) {
        case 1: set_intf(x, n, t); break;                       /* any change */
        case 2: if (!level) set_intf(x, n, t); break;           /* falling */
        case 3: if (level) set_intf(x, n, t); break;            /* rising */
        default: break;                                         /* low level: no flag */
        }
    }
    irqs(x);
}

static uint8_t ex_read(void *dev, unsigned reg, const hxe_access *a) {
    hxe_avr_exint *x = dev;
    (void)a;
    switch (reg) {
    case R_EICRA: return x->eicra;
    case R_EIMSK: return x->eimsk;
    case R_EIFR:  return x->eifr;
    case R_PCICR: return x->pcicr;
    case R_PCIFR: return x->pcifr;
    default:      return x->pcmsk[reg - R_PCMSK0];
    }
}

static void ex_write(void *dev, unsigned reg, uint8_t v, const hxe_access *a) {
    hxe_avr_exint *x = dev;
    (void)a;
    switch (reg) {
    case R_EICRA: x->eicra = v & 0x0F; break;
    case R_EIMSK: x->eimsk = v & 0x03; break;
    case R_EIFR:  x->eifr &= (uint8_t)~(v & 0x03); break;      /* write 1 to clear */
    case R_PCICR: x->pcicr = v & 0x07; break;
    case R_PCIFR: x->pcifr &= (uint8_t)~(v & 0x07); break;
    case R_PCMSK1: x->pcmsk[1] = v & 0x7F; break;              /* PCINT8-14: PC7 doesn't exist */
    default:      x->pcmsk[reg - R_PCMSK0] = v; break;
    }
    irqs(x);
}

void hxe_avr_exint_ack(hxe_avr_exint *x, int vec) {
    if (vec == x->vec_int0 || vec == x->vec_int0 + 1) x->eifr &= (uint8_t)~(1u << (vec - x->vec_int0));
    else if (vec >= x->vec_pcint0 && vec < x->vec_pcint0 + 3) x->pcifr &= (uint8_t)~(1u << (vec - x->vec_pcint0));
    else return;
    irqs(x);
}

void hxe_avr_exint_init(hxe_avr_exint *x, hxe_avr *cpu, hxe_space *data,
                        uint16_t eicra, uint16_t eimsk, uint16_t eifr,
                        uint16_t pcicr, uint16_t pcifr, uint16_t pcmsk0,
                        hxe_avr_port *pc0, hxe_avr_port *pc1, hxe_avr_port *pc2,
                        hxe_avr_port *int0_port, int int0_bit, hxe_avr_port *int1_port, int int1_bit,
                        int vec_int0, int vec_pcint0) {
    *x = (hxe_avr_exint){ .cpu = cpu, .pcport = { pc0, pc1, pc2 }, .intport = { int0_port, int1_port },
                          .intbit = { int0_bit, int1_bit }, .vec_int0 = vec_int0, .vec_pcint0 = vec_pcint0 };
    for (int g = 0; g < 3; g++) {
        x->last[g] = hxe_avr_port_pins(x->pcport[g]);
        x->pcport[g]->on_change = on_change;
        x->pcport[g]->on_change_ctx = x;
    }
    hxe_space_map_io(data, eicra,      "EICRA",  ex_read, ex_write, x, R_EICRA);
    hxe_space_map_io(data, eimsk,      "EIMSK",  ex_read, ex_write, x, R_EIMSK);
    hxe_space_map_io(data, eifr,       "EIFR",   ex_read, ex_write, x, R_EIFR);
    hxe_space_map_io(data, pcicr,      "PCICR",  ex_read, ex_write, x, R_PCICR);
    hxe_space_map_io(data, pcifr,      "PCIFR",  ex_read, ex_write, x, R_PCIFR);
    hxe_space_map_io(data, pcmsk0,     "PCMSK0", ex_read, ex_write, x, R_PCMSK0);
    hxe_space_map_io(data, pcmsk0 + 1, "PCMSK1", ex_read, ex_write, x, R_PCMSK1);
    hxe_space_map_io(data, pcmsk0 + 2, "PCMSK2", ex_read, ex_write, x, R_PCMSK2);
}

void hxe_avr_exint_reset(hxe_avr_exint *x) {
    x->eicra = x->eimsk = x->eifr = x->pcicr = x->pcifr = 0;
    for (int g = 0; g < 3; g++) { x->pcmsk[g] = 0; x->last[g] = hxe_avr_port_pins(x->pcport[g]); }
    irqs(x);
}
