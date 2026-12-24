/* hxe_avr_timer.h -- AVR timer/counters (Timer0 and Timer2 layout: 8 bits,
 * two compare units, TCCRxA/TCCRxB/TCNTx/OCRxA/OCRxB/TIMSKx/TIFRx).
 *
 * Event-driven: the counter isn't ticked. Its value is worked out from the
 * time when firmware reads it, and an event is scheduled for the next timer
 * clock edge where anything happens (a flag sets, an output pin changes, a
 * double-buffered OCR takes its new value). So an idle timer costs nothing
 * and a running one costs one event per flag.
 *
 * Timer clock edges fall at multiples of the prescaled period from reset (the
 * prescaler runs freely, as on the chip). At each edge the counter goes from
 * c to its next value, and the edge's events follow from c:
 *   - normal, CTC, fast PWM (counting up): a compare unit matches when c equals
 *     its OCR, so its flag sets on the edge that leaves the match value; TOV
 *     sets on the edge that wraps from TOP (CTC: only from MAX);
 *   - phase correct (up to TOP, down to BOTTOM): a unit matches on the edge
 *     that arrives at its OCR, and TOV sets on the edge that arrives at BOTTOM.
 * OCRx is written straight through in normal and CTC modes; in fast PWM it
 * takes effect at BOTTOM and in phase correct at TOP. */
#ifndef HXE_AVR_TIMER_H
#define HXE_AVR_TIMER_H

#include "hxe_avr.h"
#include "hxe_avr_port.h"

typedef enum { HXE_TM_NORMAL, HXE_TM_CTC, HXE_TM_FAST, HXE_TM_PHASE, HXE_TM_RESERVED } hxe_tm_kind;

typedef struct hxe_avr_timer8 {
    const char *name;          /* "TIMER0" */
    hxe_avr    *cpu;
    hxe_sched  *sched;
    hxe_event   ev;
    const uint16_t *prescale;  /* CS0..7 to the divider; 0 stopped, 0xFFFF external (not modelled) */
    int         vec_compa, vec_compb, vec_ovf;
    hxe_avr_port *oc_port[2];  /* OCxA, OCxB pins */
    int         oc_bit[2];

    uint8_t     tccra, tccrb, timsk, tifr;
    uint8_t     ocr[2], ocr_buf[2];
    uint8_t     count;
    int8_t      dir;           /* phase correct: +1 up, -1 down */
    bool        oc[2];         /* the compare output latches */
    uint64_t    edge;          /* the last edge applied */
    hxe_time    period;        /* the timer clock's period; 0 stopped */
    uint64_t    ev_edge;       /* the edge the pending event is for */
    bool        ext_reported;
} hxe_avr_timer8;

extern const uint16_t hxe_avr_t0_prescale[8];   /* 0, 1, 8, 64, 256, 1024, T0 falling, T0 rising */
extern const uint16_t hxe_avr_t2_prescale[8];   /* 0, 1, 8, 32, 64, 128, 256, 1024 */

/* addresses: TIFR, TCCRA (TCCRB, TCNT, OCRA and OCRB follow it), TIMSK */
void hxe_avr_timer8_init(hxe_avr_timer8 *t, const char *name, hxe_avr *cpu, hxe_space *data,
                         uint16_t tifr, uint16_t tccra, uint16_t timsk, const uint16_t *prescale,
                         int vec_compa, int vec_compb, int vec_ovf,
                         hxe_avr_port *oca_port, int oca_bit, hxe_avr_port *ocb_port, int ocb_bit);
void hxe_avr_timer8_ack(hxe_avr_timer8 *t, int vec);     /* the CPU took one of its vectors */
uint8_t hxe_avr_timer8_count(hxe_avr_timer8 *t);         /* TCNT now (debugger view) */

#endif
