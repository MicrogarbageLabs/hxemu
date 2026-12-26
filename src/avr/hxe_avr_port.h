/* hxe_avr_port.h -- an AVR I/O port: PINx, DDRx and PORTx over eight pins.
 *
 * Each pin is a net. As an output (DDR set) the port drives it to PORT's
 * bit; as an input with PORT's bit set it pulls it up (unless MCUCR.PUD);
 * otherwise it leaves it floating. A peripheral can take a pin over (a timer's
 * compare output, the USART's TXD): its override decides the level while it
 * holds the pin. Reading PINx reads the nets; writing a 1 to a PINx bit toggles
 * PORTx's bit, as on megaAVR. Input changes go to on_change (pin-change and
 * external interrupts). */
#ifndef HXE_AVR_PORT_H
#define HXE_AVR_PORT_H

#include "core/hxe_net.h"
#include "core/hxe_space.h"

typedef struct hxe_avr_port hxe_avr_port;

/* a peripheral holding a pin: returns its level (0 or 1), or -1 when it lets go */
typedef int (*hxe_avr_pin_override)(void *ctx, int bit);

struct hxe_avr_port {
    char          letter;
    uint8_t       ddr, port;
    const bool   *pud;                    /* MCUCR.PUD: pull-ups disabled */
    hxe_net       net[8];
    hxe_net_drv   drv[8];
    hxe_net_listener lis[8];
    char          names[8][4];            /* "PB5" */
    struct { hxe_avr_pin_override fn; void *ctx; } ovr[8];
    void        (*on_change)(void *ctx, hxe_avr_port *p, int bit, int level, hxe_time t);
    void         *on_change_ctx;
};

/* maps PINx, DDRx, PORTx at pin_addr, pin_addr + 1, pin_addr + 2 */
void hxe_avr_port_init(hxe_avr_port *p, char letter, hxe_space *data, uint16_t pin_addr,
                       hxe_sched *s, const bool *pud);
void hxe_avr_port_override(hxe_avr_port *p, int bit, hxe_avr_pin_override fn, void *ctx);
/* re-drive pins after a change in DDR, PORT, PUD or an override's level */
void hxe_avr_port_refresh(hxe_avr_port *p, int bit);
void hxe_avr_port_refresh_all(hxe_avr_port *p);
uint8_t hxe_avr_port_pins(const hxe_avr_port *p);   /* what PINx reads */
void hxe_avr_port_reset(hxe_avr_port *p);           /* DDR and PORT to 0: every pin an input, floating */

#endif
