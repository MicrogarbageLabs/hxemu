/* hxe_i2c.h -- an I2C (TWI) bus: transactions, not bits.
 *
 * A master addresses a device (start), then writes or reads bytes, and ends
 * with a stop or a repeated start. Each device on the bus answers for its
 * 7-bit address: whether it ACKs being addressed and each byte written to it,
 * and the bytes it returns on reads. The master's ACK or NACK after each byte
 * it reads tells the device whether another byte is wanted. An address nobody
 * answers is NACKed, as with nothing pulling SDA low.
 *
 * Timing is the master's: it knows its SCL rate, and a device that stretches
 * the clock isn't modelled yet. */
#ifndef HXE_I2C_H
#define HXE_I2C_H

#include "hxe_time.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct hxe_i2c_dev hxe_i2c_dev;
struct hxe_i2c_dev {
    uint8_t  addr;                                    /* 7-bit */
    const char *name;
    bool    (*start)(void *ctx, bool read, hxe_time t);      /* addressed: ACK? */
    bool    (*write)(void *ctx, uint8_t b, hxe_time t);      /* a byte written: ACK? */
    uint8_t (*read)(void *ctx, bool ack, hxe_time t);        /* a byte read; ack: the master wants more */
    void    (*stop)(void *ctx, hxe_time t);                  /* a stop, or a repeated start to anyone */
    void     *ctx;
    hxe_i2c_dev *next;
};

typedef struct hxe_i2c_bus {
    const char  *name;
    hxe_i2c_dev *devs;
    hxe_i2c_dev *cur;          /* the device addressed, while a transaction is open */
} hxe_i2c_bus;

void    hxe_i2c_attach(hxe_i2c_bus *b, hxe_i2c_dev *d);
/* a start (or repeated start) and the address byte; returns the ACK */
bool    hxe_i2c_start(hxe_i2c_bus *b, uint8_t addr7, bool read, hxe_time t);
bool    hxe_i2c_write(hxe_i2c_bus *b, uint8_t v, hxe_time t);          /* the ACK; NACK with nobody addressed */
uint8_t hxe_i2c_read(hxe_i2c_bus *b, bool ack, hxe_time t);           /* 0xFF with nobody addressed */
void    hxe_i2c_stop(hxe_i2c_bus *b, hxe_time t);

#endif
