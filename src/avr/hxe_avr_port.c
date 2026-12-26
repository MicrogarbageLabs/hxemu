/* hxe_avr_port.c */
#include "hxe_avr_port.h"

#include <stdio.h>
#include <string.h>

enum { REG_PIN, REG_DDR, REG_PORT };

uint8_t hxe_avr_port_pins(const hxe_avr_port *p) {
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) if (hxe_net_bit(&p->net[i])) v |= (uint8_t)(1u << i);
    return v;
}

void hxe_avr_port_refresh(hxe_avr_port *p, int i) {
    uint8_t m = (uint8_t)(1u << i);
    hxe_drive d;
    int o = p->ovr[i].fn ? p->ovr[i].fn(p->ovr[i].ctx, i) : -1;
    if (o >= 0) d = o ? HXE_DRIVE_1 : HXE_DRIVE_0;
    else if (p->ddr & m) d = (p->port & m) ? HXE_DRIVE_1 : HXE_DRIVE_0;
    else if ((p->port & m) && !(p->pud && *p->pud)) d = HXE_PULL_1;
    else d = HXE_DRIVE_Z;
    hxe_net_drive(&p->drv[i], d);
}

void hxe_avr_port_refresh_all(hxe_avr_port *p) {
    for (int i = 0; i < 8; i++) hxe_avr_port_refresh(p, i);
}

void hxe_avr_port_override(hxe_avr_port *p, int bit, hxe_avr_pin_override fn, void *ctx) {
    p->ovr[bit].fn = fn;
    p->ovr[bit].ctx = ctx;
    hxe_avr_port_refresh(p, bit);
}

static uint8_t port_read(void *dev, unsigned reg, const hxe_access *a) {
    (void)a;
    hxe_avr_port *p = dev;
    switch (reg) {
    case REG_PIN:  return hxe_avr_port_pins(p);
    case REG_DDR:  return p->ddr;
    default:       return p->port;
    }
}

static void port_write(void *dev, unsigned reg, uint8_t v, const hxe_access *a) {
    (void)a;
    hxe_avr_port *p = dev;
    uint8_t changed;
    switch (reg) {
    case REG_PIN:  changed = v; p->port ^= v; break;          /* writing 1 toggles PORTx */
    case REG_DDR:  changed = p->ddr ^ v; p->ddr = v; break;
    default:       changed = p->port ^ v; p->port = v; break;
    }
    for (int i = 0; i < 8; i++) if (changed & (1u << i)) hxe_avr_port_refresh(p, i);
}

static void pin_changed(void *ctx, hxe_net *n, hxe_level lvl, hxe_time t) {
    hxe_avr_port *p = ctx;
    int bit = (int)(n - p->net);
    if (p->on_change) p->on_change(p->on_change_ctx, p, bit, lvl == HXE_LVL_1, t);
}

void hxe_avr_port_init(hxe_avr_port *p, char letter, hxe_space *data, uint16_t pin_addr,
                       hxe_sched *s, const bool *pud) {
    memset(p, 0, sizeof *p);
    p->letter = letter;
    p->pud = pud;
    for (int i = 0; i < 8; i++) {
        snprintf(p->names[i], sizeof p->names[i], "P%c%d", letter, i);
        hxe_net_init(&p->net[i], p->names[i], s);
        hxe_net_attach(&p->net[i], &p->drv[i]);
        hxe_net_listen(&p->net[i], &p->lis[i], pin_changed, p);
    }
    static char rn[3][3][6];
    int k = letter - 'B';
    if (k < 0 || k > 2) k = 0;
    snprintf(rn[k][0], 6, "PIN%c", letter);
    snprintf(rn[k][1], 6, "DDR%c", letter);
    snprintf(rn[k][2], 6, "PORT%c", letter);
    hxe_space_map_io(data, pin_addr,     rn[k][0], port_read, port_write, p, REG_PIN);
    hxe_space_map_io(data, pin_addr + 1, rn[k][1], port_read, port_write, p, REG_DDR);
    hxe_space_map_io(data, pin_addr + 2, rn[k][2], port_read, port_write, p, REG_PORT);
}

void hxe_avr_port_reset(hxe_avr_port *p) {
    p->ddr = p->port = 0;
    hxe_avr_port_refresh_all(p);
}
