/* hxe_avr_usart.h -- the megaAVR USART in asynchronous mode (UCSRnA/B/C,
 * UBRRn, UDRn), on a UART wire.
 *
 * Transmit: a byte written to UDRn moves into the shift register when it is
 * free, and the frame arrives at the peer when its last stop bit ends, at the
 * baud rate UBRRn and U2Xn give. UDRE clears while a second byte waits behind
 * the one shifting; TXC sets when the shift register empties with nothing
 * waiting.
 *
 * Receive: a two-byte FIFO, as on the chip. A frame whose bit time or layout
 * doesn't match the receiver's settings sets FE; a frame arriving with the
 * FIFO full and a byte in the shift register is lost and sets DOR. FE, DOR and
 * UPE belong to the byte at the head of the FIFO, so they are read before
 * UDRn, as the datasheet says.
 *
 * Synchronous and SPI-master modes aren't modelled (reported once). */
#ifndef HXE_AVR_USART_H
#define HXE_AVR_USART_H

#include "hxe_avr.h"
#include "core/hxe_uart.h"

typedef struct hxe_avr_usart {
    const char  *name;
    hxe_avr     *cpu;
    hxe_sched   *sched;
    hxe_uart_end end;
    hxe_event    tx_done;
    int          vec_rx, vec_udre, vec_tx;

    uint8_t      ucsra, ucsrb, ucsrc;
    uint16_t     ubrr;
    uint16_t     tx_shift, tx_buf;
    bool         tx_busy, tx_full;
    struct { uint16_t data; uint8_t err; } fifo[2];   /* err: FE, DOR, UPE as in UCSRnA */
    int          nfifo;
    bool         sync_reported;
} hxe_avr_usart;

/* registers from ucsra: UCSRnA, B, C, (reserved), UBRRnL, UBRRnH, UDRn */
void hxe_avr_usart_init(hxe_avr_usart *u, const char *name, hxe_avr *cpu, hxe_space *data,
                        uint16_t ucsra, int vec_rx, int vec_udre, int vec_tx);
void hxe_avr_usart_ack(hxe_avr_usart *u, int vec);
hxe_time hxe_avr_usart_bit_time(const hxe_avr_usart *u);
void hxe_avr_usart_reset(hxe_avr_usart *u);       /* a frame being sent is cut off */

#endif
