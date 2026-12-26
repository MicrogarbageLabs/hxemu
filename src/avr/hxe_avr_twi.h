/* hxe_avr_twi.h -- the megaAVR TWI (I2C) as a bus master (TWBR, TWSR, TWAR,
 * TWDR, TWCR, TWAMR) on an I2C bus.
 *
 * Firmware drives it the way the datasheet's tables describe: writing TWCR
 * with TWINT set starts the next step (START, the address, a data byte, a
 * byte read with TWEA as its ACK, STOP), and TWINT sets again with the status
 * code in TWSR when the step is done, at the SCL rate TWBR and TWPS give
 * (fosc / (16 + 2 * TWBR * 4^TWPS)): a start or stop takes one SCL period, a
 * byte nine. STOP sets no TWINT; TWSTO clears when it's done. Writing TWDR
 * while TWINT is clear sets TWWC.
 *
 * SDA and SCL need pull-ups on a real bus, or it stays low and the TWI hangs:
 * a START with either line not high is reported once (the transfer goes ahead,
 * so the firmware's own logic can still be followed). Slave mode (TWAR,
 * TWAMR), arbitration with another master and clock stretching aren't
 * modelled yet. */
#ifndef HXE_AVR_TWI_H
#define HXE_AVR_TWI_H

#include "hxe_avr.h"
#include "core/hxe_i2c.h"
#include "core/hxe_net.h"

typedef struct hxe_avr_twi {
    hxe_avr     *cpu;
    hxe_sched   *sched;
    hxe_event    done;
    int          vec;
    hxe_i2c_bus  bus;              /* devices attach here */
    const hxe_net *sda, *scl;

    uint8_t      twbr, twsr, twar, twdr, twcr, twamr;
    enum { TWI_IDLE, TWI_STARTED, TWI_MT, TWI_MR, TWI_HELD } state;   /* HELD: own the bus after SLA+R was NACKed */
    uint8_t      next_status;      /* what TWSR shows when the step finishes */
    int          next_data;        /* a byte read, for TWDR when the step finishes; -1 none */
    bool         stopping, busy;
    bool         pullup_reported, slave_reported, held_reported;
} hxe_avr_twi;

/* registers from twbr: TWBR, TWSR, TWAR, TWDR, TWCR, TWAMR */
void hxe_avr_twi_init(hxe_avr_twi *w, hxe_avr *cpu, hxe_space *data, uint16_t twbr, int vec,
                      const hxe_net *sda, const hxe_net *scl);
void hxe_avr_twi_ack(hxe_avr_twi *w, int vec);
void hxe_avr_twi_reset(hxe_avr_twi *w);          /* lets go of the bus; its devices stay */
hxe_time hxe_avr_twi_scl_period(const hxe_avr_twi *w);

#endif
