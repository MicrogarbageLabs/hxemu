/* hxe_spi.h -- an SPI bus: bytes, not bits.
 *
 * The master (a chip's SPI, or a device model playing master) exchanges a byte
 * with every device whose chip select is low, at the moment the byte's last
 * clock edge ends. A device answers with the byte it had ready to shift out,
 * which can't depend on the byte coming in, as on the wire. Each device keeps
 * its own framing by listening to its chip-select net (a sensor ends a burst
 * when CS rises). The transfer says how it was clocked (mode, bit order, clock
 * period), so a device can report a master set up differently from it.
 *
 * No device selected reads 0xFF (MISO pulled up, or floating high); two
 * selected at once is bus contention, reported, and the last one wins. */
#ifndef HXE_SPI_H
#define HXE_SPI_H

#include "hxe_net.h"

typedef struct hxe_spi_fmt {
    uint8_t  mode;            /* CPOL << 1 | CPHA */
    bool     lsb_first;
    hxe_time sck_period;
} hxe_spi_fmt;

typedef struct hxe_spi_dev hxe_spi_dev;
struct hxe_spi_dev {
    const hxe_net *cs;        /* selected while low; NULL: always selected */
    /* the byte it shifts out, or -1 when it doesn't drive MISO (not listening) */
    int  (*xfer)(void *ctx, uint8_t mosi, const hxe_spi_fmt *f, hxe_time t);
    void  *ctx;
    const char *name;
    hxe_spi_dev *next;
};

typedef struct hxe_spi_bus {
    const char  *name;
    hxe_spi_dev *devs;
    bool         contention_reported;
} hxe_spi_bus;

void    hxe_spi_attach(hxe_spi_bus *b, hxe_spi_dev *d);
/* one byte from the master; from is the master's own entry (skipped), or NULL */
uint8_t hxe_spi_xfer(hxe_spi_bus *b, const hxe_spi_dev *from, uint8_t mosi, const hxe_spi_fmt *f, hxe_time t);

#endif
