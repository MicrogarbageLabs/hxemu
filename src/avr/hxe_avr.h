/* hxe_avr.h -- the AVR CPU core.
 *
 * One core for the family; a variant record says which instructions exist
 * (AVR1 through AVR6 differ in MUL, MOVW, JMP/CALL, LPM Rd,Z, EIJMP...) and
 * how wide the PC is. An instruction a variant doesn't have traps the way the
 * silicon does: it is executed as a NOP and reported once.
 *
 * Timing is the datasheets' cycle counts (megaAVR, "AVRe+"), so time is exact
 * to the cycle. The core keeps its registers, SREG and SP itself and answers
 * for them in the data space (R0-R31 at 0x00, SREG and SP in the I/O area),
 * so firmware that reaches them through a pointer works.
 *
 * Interrupts: a peripheral raises a vector's line while its flag and enable
 * are both set; the core takes the lowest-numbered pending vector at an
 * instruction boundary when I is set, and calls the vector's ack (most AVR
 * flags clear when their vector runs). After SEI and RETI one more instruction
 * runs before the next interrupt, as on the chip. */
#ifndef HXE_AVR_H
#define HXE_AVR_H

#include "core/hxe_sched.h"
#include "core/hxe_space.h"

#include <stdbool.h>
#include <stdint.h>

/* instruction groups present in a variant */
enum {
    HXE_AVR_MUL   = 1 << 0,   /* MUL, MULS, MULSU, FMUL, FMULS, FMULSU */
    HXE_AVR_MOVW  = 1 << 1,
    HXE_AVR_JMP   = 1 << 2,   /* JMP, CALL */
    HXE_AVR_LPMX  = 1 << 3,   /* LPM Rd,Z and LPM Rd,Z+ */
    HXE_AVR_SPM   = 1 << 4,
    HXE_AVR_BREAK = 1 << 5,
    HXE_AVR_ELPM  = 1 << 6,   /* ELPM, RAMPZ */
    HXE_AVR_EIJMP = 1 << 7,   /* EIJMP, EICALL, EIND */
};

#define HXE_AVR_ISA_AVR25 (HXE_AVR_MOVW | HXE_AVR_LPMX | HXE_AVR_SPM | HXE_AVR_BREAK)
#define HXE_AVR_ISA_AVR4  (HXE_AVR_ISA_AVR25 | HXE_AVR_MUL)
#define HXE_AVR_ISA_AVR5  (HXE_AVR_ISA_AVR4 | HXE_AVR_JMP)
#define HXE_AVR_ISA_AVR51 (HXE_AVR_ISA_AVR5 | HXE_AVR_ELPM)
#define HXE_AVR_ISA_AVR6  (HXE_AVR_ISA_AVR51 | HXE_AVR_EIJMP)

typedef struct hxe_avr_variant {
    const char *name;        /* "avr5" */
    unsigned    isa;
    uint8_t     pc_bytes;    /* bytes a return address takes on the stack: 2, or 3 past 128 KB */
    uint8_t     vector_words;/* a vector's size: 2 (JMP) on parts with JMP, else 1 */
} hxe_avr_variant;

extern const hxe_avr_variant hxe_avr_avr5;

/* SREG */
enum { HXE_SREG_C = 1, HXE_SREG_Z = 2, HXE_SREG_N = 4, HXE_SREG_V = 8,
       HXE_SREG_S = 16, HXE_SREG_H = 32, HXE_SREG_T = 64, HXE_SREG_I = 128 };

typedef enum { HXE_AVR_RUNNING, HXE_AVR_SLEEPING, HXE_AVR_STOPPED } hxe_avr_state;
typedef enum { HXE_AVR_STOP_NONE, HXE_AVR_STOP_BREAKPOINT, HXE_AVR_STOP_BREAK, HXE_AVR_STOP_STEP,
               HXE_AVR_STOP_REQUEST } hxe_avr_stop;

typedef struct hxe_avr hxe_avr;

/* a shadow call stack entry: the core records each call and interrupt entry
 * and drops them as the stack unwinds, so a debugger has exact backtraces
 * without unwind tables (which compilers don't emit for AVR) */
typedef struct hxe_avr_frame {
    uint32_t ret;            /* the return address, in words */
    uint32_t entry;          /* where the call went, in words */
    uint16_t sp;             /* SP after the return address was pushed */
    bool     irq;            /* an interrupt, not a call */
} hxe_avr_frame;

#define HXE_AVR_SHADOW_MAX 128

/* what the chip around the core answers */
typedef struct hxe_avr_hooks {
    bool (*sleep)(void *ctx, hxe_avr *c);              /* SLEEP: whether to sleep (SMCR.SE) */
    void (*wdr)(void *ctx, hxe_avr *c);                /* WDR */
    void (*spm)(void *ctx, hxe_avr *c);                /* SPM */
    void (*irq_ack)(void *ctx, hxe_avr *c, int vector);/* a vector was taken */
    void  *ctx;
} hxe_avr_hooks;

struct hxe_avr {
    const hxe_avr_variant *v;
    uint8_t   r[32];
    uint8_t   sreg;
    uint16_t  sp;
    uint32_t  pc;            /* in words */
    uint32_t  reset_pc;      /* where reset starts, in words: 0, or a boot section (BOOTRST) */
    uint32_t  vec_base;      /* where the vectors are, in words: 0, or a boot section (IVSEL) */

    const uint8_t *flash;    /* the program space, little-endian words */
    uint32_t  flash_size;    /* bytes, a power of two */
    uint32_t  pc_mask;
    hxe_space *data;

    hxe_sched *sched;
    hxe_time  period;        /* one cycle */
    hxe_time  t, t_end;      /* the time now, and where this batch stops */
    uint64_t  cycles;        /* since reset */
    uint64_t  instructions;

    uint64_t  irq_pending;   /* bit n: vector n's line is raised */
    bool      irq_hold;      /* SEI or RETI just ran: one more instruction first */
    hxe_avr_state state;
    hxe_avr_stop  stop;

    uint8_t  *bp;            /* breakpoints: a bit per program word, NULL when none */
    bool      step;          /* stop after one instruction */
    /* checked after every instruction when set: true stops the core (HXE_AVR_STOP_STEP) */
    bool    (*stop_check)(void *ctx, hxe_avr *c);
    void     *stop_ctx;
    hxe_avr_frame *shadow;   /* the shadow call stack, when enabled (hxe_avr_shadow) */
    int       depth;         /* its entries; may pass HXE_AVR_SHADOW_MAX (the deepest are then not kept) */
    hxe_avr_hooks hooks;
    int       stall;         /* cycles a peripheral adds to the current instruction (EEPROM access) */
    hxe_access acc;
    unsigned  illegal_reported;
};

/* data must outlive the core; flash too (the core reads it directly). The
 * core maps R0-R31, SREG (0x5F) and SP (0x5D, 0x5E) into data. */
void hxe_avr_init(hxe_avr *c, const hxe_avr_variant *v, const uint8_t *flash, uint32_t flash_size,
                  hxe_space *data, uint16_t ramend, hxe_sched *s, uint64_t hz);
/* registers, SREG, SP, PC; SRAM and breakpoints are kept, as on the chip and a debugger */
void hxe_avr_reset(hxe_avr *c, uint16_t ramend);
void hxe_avr_set_clock(hxe_avr *c, uint64_t hz);

/* a peripheral's vector line */
static inline void hxe_avr_irq(hxe_avr *c, int vector, bool raised) {
    if (raised) c->irq_pending |= 1ull << vector; else c->irq_pending &= ~(1ull << vector);
}

/* the runner the scheduler drives: run whole instructions until end */
hxe_runner hxe_avr_runner(hxe_avr *c);
hxe_time   hxe_avr_run(void *ctx, hxe_time start, hxe_time end);

/* one instruction (or the interrupt entry before it); returns its cycles */
int  hxe_avr_step(hxe_avr *c);

void hxe_avr_set_breakpoint(hxe_avr *c, uint32_t word, bool on);
/* start (or stop) keeping the shadow call stack; it starts empty */
void hxe_avr_shadow(hxe_avr *c, bool on);
/* whether instruction word op takes two words (LDS, STS, JMP, CALL) */
bool hxe_avr_is_32bit(uint16_t op);

#endif
