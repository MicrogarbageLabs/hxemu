/* hxe_i2c.c */
#include "hxe_i2c.h"

#include <stddef.h>

void hxe_i2c_attach(hxe_i2c_bus *b, hxe_i2c_dev *d) {
    d->next = b->devs;
    b->devs = d;
}

static void end(hxe_i2c_bus *b, hxe_time t) {
    if (b->cur && b->cur->stop) b->cur->stop(b->cur->ctx, t);
    b->cur = NULL;
}

bool hxe_i2c_start(hxe_i2c_bus *b, uint8_t addr7, bool read, hxe_time t) {
    end(b, t);
    for (hxe_i2c_dev *d = b->devs; d; d = d->next) {
        if (d->addr != addr7) continue;
        if (d->start && !d->start(d->ctx, read, t)) return false;
        b->cur = d;
        return true;
    }
    return false;
}

bool hxe_i2c_write(hxe_i2c_bus *b, uint8_t v, hxe_time t) {
    if (!b->cur) return false;
    return b->cur->write ? b->cur->write(b->cur->ctx, v, t) : false;
}

uint8_t hxe_i2c_read(hxe_i2c_bus *b, bool ack, hxe_time t) {
    if (!b->cur || !b->cur->read) return 0xFF;
    return b->cur->read(b->cur->ctx, ack, t);
}

void hxe_i2c_stop(hxe_i2c_bus *b, hxe_time t) { end(b, t); }
