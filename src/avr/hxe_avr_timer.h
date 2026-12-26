/* hxe_avr_timer.h -- AVR timer/counters: the 8-bit layout (Timer0, Timer2:
 * TCCRxA/TCCRxB/TCNTx/OCRxA/OCRxB/TIMSKx/TIFRx) and the 16-bit one (Timer1:
 * TCCR1A/B/C, TCNT1, ICR1, OCR1A, OCR1B, through the TEMP register), over one
 * counter engine.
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
 *   - phase correct and phase and frequency correct (up to TOP, down to
 *     BOTTOM): a unit matches on the edge that arrives at its OCR, and TOV
 *     sets on the edge that arrives at BOTTOM.
 * OCRx is written straight through in normal and CTC modes; it takes effect at
 * BOTTOM in fast PWM and phase and frequency correct, at TOP in phase correct.
 * With ICR1 as TOP, ICF1 sets at TOP. Input capture from the ICP1 pin isn't
 * modelled yet. */
#ifndef HXE_AVR_TIMER_H
#define HXE_AVR_TIMER_H

#include "hxe_avr.h"
#include "hxe_avr_port.h"

typedef enum { HXE_TM_NORMAL, HXE_TM_CTC, HXE_TM_FAST, HXE_TM_PHASE, HXE_TM_PHASE_FREQ, HXE_TM_RESERVED } hxe_tm_kind;
typedef enum { HXE_TOP_FIXED, HXE_TOP_OCRA, HXE_TOP_ICR } hxe_tm_top;

typedef struct hxe_avr_timer {
    char        name[8];       /* "TIMER0" */
    char        rname[13][8];  /* its registers' names */
    hxe_avr    *cpu;
    hxe_sched  *sched;
    hxe_event   ev;
    bool        wide;          /* 16 bits (Timer1) */
    uint16_t    max;           /* 0xFF or 0xFFFF */
    const uint16_t *prescale;  /* CS0..7 to the divider; 0 stopped, 0xFFFF external (not modelled) */
    int         vec_compa, vec_compb, vec_ovf, vec_capt;
    hxe_avr_port *oc_port[2];  /* OCxA, OCxB pins */
    int         oc_bit[2];
    struct hxe_avr_timer_oc { struct hxe_avr_timer *t; int u; } oc_ctx[2];   /* the pins' override contexts */

    uint8_t     tccra, tccrb, timsk, tifr;
    uint16_t    ocr[2], ocr_buf[2], icr;
    uint16_t    count;
    uint8_t     temp;          /* Timer1's TEMP: the high byte of a 16-bit access */
    int8_t      dir;           /* the up-down modes: +1 up, -1 down */
    bool        oc[2];         /* the compare output latches */
    uint64_t    edge;          /* the last edge applied */
    hxe_time    period;        /* the timer clock's period; 0 stopped */
    uint64_t    ev_edge;       /* the edge the pending event is for */
    bool        ext_reported;
    /* flags that just went from 0 to 1, at their edge: the ADC's auto trigger listens */
    void      (*on_flags)(void *ctx, uint8_t rising, hxe_time when);
    void       *on_flags_ctx;
} hxe_avr_timer;

extern const uint16_t hxe_avr_t0_prescale[8];   /* 0, 1, 8, 64, 256, 1024, Tn falling, Tn rising (Timer0, Timer1) */
extern const uint16_t hxe_avr_t2_prescale[8];   /* 0, 1, 8, 32, 64, 128, 256, 1024 */

/* the 8-bit layout: TIFRx, TCCRxA (TCCRxB, TCNTx, OCRxA, OCRxB follow it), TIMSKx; n is the timer's number */
void hxe_avr_timer8_init(hxe_avr_timer *t, int n, hxe_avr *cpu, hxe_space *data,
                         uint16_t tifr, uint16_t tccra, uint16_t timsk, const uint16_t *prescale,
                         int vec_compa, int vec_compb, int vec_ovf,
                         hxe_avr_port *oca_port, int oca_bit, hxe_avr_port *ocb_port, int ocb_bit);
/* the 16-bit layout: TIFR1, TCCR1A (B, C, -, TCNT1L/H, ICR1L/H, OCR1AL/H, OCR1BL/H follow it), TIMSK1 */
void hxe_avr_timer16_init(hxe_avr_timer *t, int n, hxe_avr *cpu, hxe_space *data,
                          uint16_t tifr, uint16_t tccra, uint16_t timsk, const uint16_t *prescale,
                          int vec_capt, int vec_compa, int vec_compb, int vec_ovf,
                          hxe_avr_port *oca_port, int oca_bit, hxe_avr_port *ocb_port, int ocb_bit);
void     hxe_avr_timer_ack(hxe_avr_timer *t, int vec);      /* the CPU took one of its vectors */
uint16_t hxe_avr_timer_count(hxe_avr_timer *t);             /* TCNT now (debugger view) */
void     hxe_avr_timer_reset(hxe_avr_timer *t);

#endif
