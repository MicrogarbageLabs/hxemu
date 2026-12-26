/* hxe_avr_spi.h -- the megaAVR SPI (SPCR, SPSR, SPDR) on an SPI bus.
 *
 * Master: a byte written to SPDR is exchanged with the selected devices when
 * its eighth clock ends, at the clock SPR and SPI2X give (fosc/2 to fosc/128),
 * and SPIF sets then. Writing SPDR during a transfer sets WCOL and the byte is
 * lost. SPIF and WCOL clear when the vector runs, or by reading SPSR with SPIF
 * set and then touching SPDR. With SS an input and driven low, the SPI drops
 * to slave mode (MSTR clears, SPIF sets), as the datasheet describes for a
 * multi-master bus.
 *
 * Slave: the SPI is a device on the bus selected by its SS pin; a master
 * device's byte lands in SPDR, sets SPIF, and gets back what firmware last
 * wrote to SPDR (or the byte last received, if it wrote nothing).
 *
 * The bus is bytes (core/hxe_spi.h): SCK, MOSI and MISO don't toggle, so a
 * logic trace of those pins shows only their port levels. */
#ifndef HXE_AVR_SPI_H
#define HXE_AVR_SPI_H

#include "hxe_avr.h"
#include "hxe_avr_port.h"
#include "core/hxe_spi.h"

typedef struct hxe_avr_spi {
    hxe_avr      *cpu;
    hxe_sched    *sched;
    hxe_event     done;
    int           vec;
    hxe_spi_bus   bus;            /* devices attach here */
    hxe_spi_dev   self;           /* the SPI as a slave on its own bus */
    hxe_avr_port *ss_port;
    int           ss_bit;
    hxe_net_listener ss_lis;

    uint8_t       spcr, spsr;
    uint8_t       shift, rx;      /* the shift register; the receive buffer SPDR reads */
    bool          busy, spif_seen;
} hxe_avr_spi;

void hxe_avr_spi_init(hxe_avr_spi *s, hxe_avr *cpu, hxe_space *data, uint16_t spcr, int vec,
                      hxe_avr_port *ss_port, int ss_bit);
void hxe_avr_spi_ack(hxe_avr_spi *s, int vec);
void hxe_avr_spi_reset(hxe_avr_spi *s);          /* registers only: the bus's devices stay */
hxe_time hxe_avr_spi_sck_period(const hxe_avr_spi *s);

#endif
