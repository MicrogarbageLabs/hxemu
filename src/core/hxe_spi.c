/* hxe_spi.c */
#include "hxe_spi.h"
#include "hxe_log.h"

void hxe_spi_attach(hxe_spi_bus *b, hxe_spi_dev *d) {
    hxe_spi_dev **p = &b->devs;
    while (*p) p = &(*p)->next;          /* in attach order */
    d->next = NULL;
    *p = d;
}

uint8_t hxe_spi_xfer(hxe_spi_bus *b, const hxe_spi_dev *from, uint8_t mosi, const hxe_spi_fmt *f, hxe_time t) {
    int miso = -1, drivers = 0;
    const char *first = NULL, *second = NULL;
    for (hxe_spi_dev *d = b->devs; d; d = d->next) {
        if (d == from || !d->xfer) continue;
        if (d->cs && hxe_net_level(d->cs) != HXE_LVL_0) continue;
        int v = d->xfer(d->ctx, mosi, f, t);
        if (v < 0) continue;
        if (drivers++) second = d->name; else first = d->name;
        miso = v;
    }
    if (drivers > 1 && !b->contention_reported) {
        hxe_log(HXE_WARN, "SPI bus %s: %s and %s drive MISO at once (both selected)",
                b->name ? b->name : "?", first ? first : "?", second ? second : "?");
        b->contention_reported = true;
    }
    return miso < 0 ? 0xFF : (uint8_t)miso;
}
