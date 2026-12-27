/* hxe_avr.c -- the AVR instruction set, decoded from the 16-bit opcode.
 * Encodings and flag formulas are the AVR Instruction Set Manual's; cycle
 * counts are megaAVR's (ATmega48/88/168/328 datasheet, Instruction Set
 * Summary). */
#include "hxe_avr.h"
#include "core/hxe_log.h"

#include <stdlib.h>
#include <string.h>

const hxe_avr_variant hxe_avr_avr5 = { "avr5", HXE_AVR_ISA_AVR5, 2, 2 };

enum { SPL = 0x5D, SPH = 0x5E, SREG = 0x5F };

/* ---- the core's own registers in the data space ---------------------------- */

static uint8_t core_read(void *dev, unsigned reg, const hxe_access *a) {
    (void)a;
    hxe_avr *c = dev;
    if (reg < 32) return c->r[reg];
    switch (reg) {
    case SPL:  return (uint8_t)c->sp;
    case SPH:  return (uint8_t)(c->sp >> 8);
    case SREG: return c->sreg;
    }
    return 0;
}

static void core_write(void *dev, unsigned reg, uint8_t v, const hxe_access *a) {
    (void)a;
    hxe_avr *c = dev;
    if (reg < 32) { c->r[reg] = v; return; }
    switch (reg) {
    case SPL:  c->sp = (uint16_t)((c->sp & 0xFF00) | v); break;
    case SPH:  c->sp = (uint16_t)((c->sp & 0x00FF) | (v << 8)); break;
    case SREG: c->sreg = v; break;
    }
}

void hxe_avr_set_clock(hxe_avr *c, uint64_t hz) { c->period = hxe_period(hz); }

void hxe_avr_reset(hxe_avr *c, uint16_t ramend) {
    memset(c->r, 0, sizeof c->r);
    c->sreg = 0;
    c->sp = ramend;          /* megaAVR: SP starts at RAMEND */
    c->pc = c->reset_pc & c->pc_mask;
    c->vec_base = 0;         /* IVSEL clears on reset */
    c->irq_pending = 0;
    c->irq_hold = false;
    c->state = HXE_AVR_RUNNING;
    c->stop = HXE_AVR_STOP_NONE;
    c->depth = 0;
    c->stall = 0;
}

void hxe_avr_init(hxe_avr *c, const hxe_avr_variant *v, const uint8_t *flash, uint32_t flash_size,
                  hxe_space *data, uint16_t ramend, hxe_sched *s, uint64_t hz) {
    memset(c, 0, sizeof *c);
    c->v = v;
    c->flash = flash;
    c->flash_size = flash_size;
    c->pc_mask = flash_size / 2 - 1;
    c->data = data;
    c->sched = s;
    hxe_avr_set_clock(c, hz);
    static const char *rnames[32] = {
        "R0","R1","R2","R3","R4","R5","R6","R7","R8","R9","R10","R11","R12","R13","R14","R15",
        "R16","R17","R18","R19","R20","R21","R22","R23","R24","R25","R26","R27","R28","R29","R30","R31" };
    for (unsigned i = 0; i < 32; i++) hxe_space_map_io(data, i, rnames[i], core_read, core_write, c, i);
    hxe_space_map_io(data, SPL, "SPL", core_read, core_write, c, SPL);
    hxe_space_map_io(data, SPH, "SPH", core_read, core_write, c, SPH);
    hxe_space_map_io(data, SREG, "SREG", core_read, core_write, c, SREG);
    hxe_avr_reset(c, ramend);
}

void hxe_avr_set_breakpoint(hxe_avr *c, uint32_t word, bool on) {
    if (word > c->pc_mask) return;
    if (!c->bp) {
        if (!on) return;
        c->bp = calloc((c->pc_mask + 1 + 7) / 8, 1);
        if (!c->bp) abort();
    }
    if (on) c->bp[word >> 3] |= (uint8_t)(1u << (word & 7));
    else c->bp[word >> 3] &= (uint8_t)~(1u << (word & 7));
}

/* ---- helpers ---------------------------------------------------------------- */

static inline uint16_t fetch(const hxe_avr *c, uint32_t pc) {
    uint32_t b = (pc & c->pc_mask) * 2;
    return (uint16_t)(c->flash[b] | (c->flash[b + 1] << 8));
}

bool hxe_avr_is_32bit(uint16_t op) {
    return (op & 0xFE0F) == 0x9000 || (op & 0xFE0F) == 0x9200 ||   /* LDS, STS */
           (op & 0xFE0C) == 0x940C;                                 /* JMP, CALL */
}

static inline uint8_t rd(hxe_avr *c, uint16_t a) {
    if (a < 32) return c->r[a];
    return hxe_read8(c->data, a, &c->acc);
}

static inline void wr(hxe_avr *c, uint16_t a, uint8_t v) {
    if (a < 32) { c->r[a] = v; return; }
    hxe_write8(c->data, a, v, &c->acc);
}

static inline void push8(hxe_avr *c, uint8_t v) { wr(c, c->sp, v); c->sp--; }
static inline uint8_t pop8(hxe_avr *c) { c->sp++; return rd(c, c->sp); }

/* a return address: low byte first, so it reads big-endian upward in memory */
static void push_pc(hxe_avr *c, uint32_t pc) {
    for (int i = 0; i < c->v->pc_bytes; i++, pc >>= 8) push8(c, (uint8_t)pc);
}
static uint32_t pop_pc(hxe_avr *c) {
    uint32_t pc = 0;
    for (int i = 0; i < c->v->pc_bytes; i++) pc = (pc << 8) | pop8(c);
    return pc & c->pc_mask;
}

/* the shadow call stack: a call or interrupt pushes, and any return drops the
 * entries whose return address is now above SP (so longjmp unwinds it too) */
static void shadow_call(hxe_avr *c, uint32_t ret, uint32_t entry, bool irq) {
    if (!c->shadow) return;
    while (c->depth > 0 && c->depth <= HXE_AVR_SHADOW_MAX && c->shadow[c->depth - 1].sp <= c->sp) c->depth--;
    if (c->depth < HXE_AVR_SHADOW_MAX) c->shadow[c->depth] = (hxe_avr_frame){ ret, entry, c->sp, irq };
    c->depth++;
}

static void shadow_ret(hxe_avr *c) {
    if (!c->shadow) return;
    if (c->depth > HXE_AVR_SHADOW_MAX) { c->depth--; return; }
    while (c->depth > 0 && c->shadow[c->depth - 1].sp < c->sp) c->depth--;
}

void hxe_avr_shadow(hxe_avr *c, bool on) {
    if (on && !c->shadow) {
        c->shadow = calloc(HXE_AVR_SHADOW_MAX, sizeof *c->shadow);
        if (!c->shadow) abort();
    } else if (!on) {
        free(c->shadow);
        c->shadow = NULL;
    }
    c->depth = 0;
}

static inline uint16_t rX(const hxe_avr *c) { return (uint16_t)(c->r[26] | (c->r[27] << 8)); }
static inline uint16_t rY(const hxe_avr *c) { return (uint16_t)(c->r[28] | (c->r[29] << 8)); }
static inline uint16_t rZ(const hxe_avr *c) { return (uint16_t)(c->r[30] | (c->r[31] << 8)); }
static inline void setp(hxe_avr *c, int lo, uint16_t v) { c->r[lo] = (uint8_t)v; c->r[lo + 1] = (uint8_t)(v >> 8); }

#define FL(f, cond) do { if (cond) c->sreg |= (f); else c->sreg &= (uint8_t)~(f); } while (0)

/* N, Z and S from a result, with V already set */
static inline void nzs(hxe_avr *c, uint8_t r) {
    FL(HXE_SREG_N, r & 0x80);
    FL(HXE_SREG_Z, r == 0);
    FL(HXE_SREG_S, !!(c->sreg & HXE_SREG_N) ^ !!(c->sreg & HXE_SREG_V));
}

static void flags_add(hxe_avr *c, uint8_t d, uint8_t s, uint8_t r) {
    uint8_t carry = (uint8_t)((d & s) | (s & ~r) | (~r & d));
    FL(HXE_SREG_H, carry & 0x08);
    FL(HXE_SREG_C, carry & 0x80);
    FL(HXE_SREG_V, ((d & s & ~r) | (~d & ~s & r)) & 0x80);
    nzs(c, r);
}

/* SUB, SUBI, CP, CPI; with keep_z, SBC, SBCI, CPC: Z only stays set */
static void flags_sub(hxe_avr *c, uint8_t d, uint8_t s, uint8_t r, bool keep_z) {
    uint8_t borrow = (uint8_t)((~d & s) | (s & r) | (r & ~d));
    FL(HXE_SREG_H, borrow & 0x08);
    FL(HXE_SREG_C, borrow & 0x80);
    FL(HXE_SREG_V, ((d & ~s & ~r) | (~d & s & r)) & 0x80);
    bool z = keep_z ? (r == 0 && (c->sreg & HXE_SREG_Z)) : r == 0;
    FL(HXE_SREG_N, r & 0x80);
    FL(HXE_SREG_Z, z);
    FL(HXE_SREG_S, !!(c->sreg & HXE_SREG_N) ^ !!(c->sreg & HXE_SREG_V));
}

static void flags_logic(hxe_avr *c, uint8_t r) {
    c->sreg &= (uint8_t)~HXE_SREG_V;
    nzs(c, r);
}

/* LSR, ROR, ASR: C from bit 0, V = N ^ C */
static void flags_shift(hxe_avr *c, uint8_t d, uint8_t r) {
    FL(HXE_SREG_C, d & 1);
    FL(HXE_SREG_N, r & 0x80);
    FL(HXE_SREG_V, !!(c->sreg & HXE_SREG_N) ^ !!(c->sreg & HXE_SREG_C));
    FL(HXE_SREG_Z, r == 0);
    FL(HXE_SREG_S, !!(c->sreg & HXE_SREG_N) ^ !!(c->sreg & HXE_SREG_V));
}

static void flags_mul(hxe_avr *c, uint16_t r, bool carry) {
    FL(HXE_SREG_C, carry);
    FL(HXE_SREG_Z, r == 0);
}

static int illegal(hxe_avr *c, uint16_t op) {
    if (c->illegal_reported < 8) {
        hxe_log(HXE_WARN, "avr (%s): opcode 0x%04X at 0x%05X isn't an instruction here; run as a NOP%s",
                c->v->name, op, (unsigned)(c->pc * 2), ++c->illegal_reported == 8 ? " (no more of these)" : "");
    }
    return 1;
}

#define HAS(f) (c->v->isa & (f))
#define D5  ((op >> 4) & 0x1F)
#define R5  ((op & 0x0F) | ((op >> 5) & 0x10))
#define D4  (16 + ((op >> 4) & 0x0F))
#define K8  ((uint8_t)((op & 0x0F) | ((op >> 4) & 0xF0)))

/* skip the next instruction: 1 extra cycle, 2 if it takes two words */
static int skip(hxe_avr *c) {
    uint16_t next = fetch(c, c->pc);
    int words = hxe_avr_is_32bit(next) ? 2 : 1;
    c->pc = (c->pc + (uint32_t)words) & c->pc_mask;
    return words;
}

/* ---- one instruction ------------------------------------------------------- */

static int exec(hxe_avr *c) {
    uint32_t pc0 = c->pc;
    uint16_t op = fetch(c, pc0);
    c->acc.pc = pc0 * 2;
    c->pc = (pc0 + 1) & c->pc_mask;

    switch (op >> 12) {
    case 0x0:
        switch ((op >> 10) & 3) {
        case 0:
            if (op == 0) return 1;                                   /* NOP */
            switch ((op >> 8) & 3) {
            case 1:                                                  /* MOVW */
                if (!HAS(HXE_AVR_MOVW)) return illegal(c, op);
                { int d = ((op >> 4) & 0xF) * 2, r = (op & 0xF) * 2;
                  c->r[d] = c->r[r]; c->r[d + 1] = c->r[r + 1]; }
                return 1;
            case 2: {                                                /* MULS */
                if (!HAS(HXE_AVR_MUL)) return illegal(c, op);
                int16_t p = (int16_t)((int8_t)c->r[D4] * (int8_t)c->r[16 + (op & 0xF)]);
                setp(c, 0, (uint16_t)p);
                flags_mul(c, (uint16_t)p, p & 0x8000);
                return 2;
            }
            case 3: {                                                /* MULSU, FMUL, FMULS, FMULSU */
                if (!HAS(HXE_AVR_MUL)) return illegal(c, op);
                int d = 16 + ((op >> 4) & 7), r = 16 + (op & 7);
                int32_t p;
                bool frac = (op & 0x88) != 0x00;
                switch (op & 0x88) {
                case 0x00: p = (int8_t)c->r[d] * (int32_t)c->r[r]; break;            /* MULSU */
                case 0x08: p = (int32_t)c->r[d] * (int32_t)c->r[r]; break;           /* FMUL */
                case 0x80: p = (int8_t)c->r[d] * (int8_t)c->r[r]; break;             /* FMULS */
                default:   p = (int8_t)c->r[d] * (int32_t)c->r[r]; break;            /* FMULSU */
                }
                uint16_t u = (uint16_t)p;
                bool carry = u & 0x8000;
                if (frac) u = (uint16_t)(u << 1);
                setp(c, 0, u);
                flags_mul(c, u, carry);
                return 2;
            }
            }
            return illegal(c, op);
        case 1: {                                                    /* CPC */
            uint8_t d = c->r[D5], s = c->r[R5], r = (uint8_t)(d - s - (c->sreg & HXE_SREG_C));
            flags_sub(c, d, s, r, true);
            return 1;
        }
        case 2: {                                                    /* SBC */
            uint8_t d = c->r[D5], s = c->r[R5], r = (uint8_t)(d - s - (c->sreg & HXE_SREG_C));
            flags_sub(c, d, s, r, true);
            c->r[D5] = r;
            return 1;
        }
        default: {                                                   /* ADD (LSL) */
            uint8_t d = c->r[D5], s = c->r[R5], r = (uint8_t)(d + s);
            flags_add(c, d, s, r);
            c->r[D5] = r;
            return 1;
        }
        }
    case 0x1:
        switch ((op >> 10) & 3) {
        case 0:                                                      /* CPSE */
            if (c->r[D5] == c->r[R5]) return 1 + skip(c);
            return 1;
        case 1: {                                                    /* CP */
            uint8_t d = c->r[D5], s = c->r[R5];
            flags_sub(c, d, s, (uint8_t)(d - s), false);
            return 1;
        }
        case 2: {                                                    /* SUB */
            uint8_t d = c->r[D5], s = c->r[R5], r = (uint8_t)(d - s);
            flags_sub(c, d, s, r, false);
            c->r[D5] = r;
            return 1;
        }
        default: {                                                   /* ADC (ROL) */
            uint8_t d = c->r[D5], s = c->r[R5], r = (uint8_t)(d + s + (c->sreg & HXE_SREG_C));
            flags_add(c, d, s, r);
            c->r[D5] = r;
            return 1;
        }
        }
    case 0x2:
        switch ((op >> 10) & 3) {
        case 0: c->r[D5] &= c->r[R5]; flags_logic(c, c->r[D5]); return 1;   /* AND */
        case 1: c->r[D5] ^= c->r[R5]; flags_logic(c, c->r[D5]); return 1;   /* EOR */
        case 2: c->r[D5] |= c->r[R5]; flags_logic(c, c->r[D5]); return 1;   /* OR */
        default: c->r[D5] = c->r[R5]; return 1;                             /* MOV */
        }
    case 0x3: {                                                      /* CPI */
        uint8_t d = c->r[D4], k = K8;
        flags_sub(c, d, k, (uint8_t)(d - k), false);
        return 1;
    }
    case 0x4: {                                                      /* SBCI */
        uint8_t d = c->r[D4], k = K8, r = (uint8_t)(d - k - (c->sreg & HXE_SREG_C));
        flags_sub(c, d, k, r, true);
        c->r[D4] = r;
        return 1;
    }
    case 0x5: {                                                      /* SUBI */
        uint8_t d = c->r[D4], k = K8, r = (uint8_t)(d - k);
        flags_sub(c, d, k, r, false);
        c->r[D4] = r;
        return 1;
    }
    case 0x6: c->r[D4] |= K8; flags_logic(c, c->r[D4]); return 1;          /* ORI (SBR) */
    case 0x7: c->r[D4] &= K8; flags_logic(c, c->r[D4]); return 1;          /* ANDI (CBR) */
    case 0x8: case 0xA: {                                            /* LDD/STD Y+q, Z+q (LD/ST Y, Z) */
        unsigned q = (op & 7) | ((op >> 7) & 0x18) | ((op >> 8) & 0x20);
        uint16_t base = (op & 0x08) ? rY(c) : rZ(c);
        uint16_t a = (uint16_t)(base + q);
        if (op & 0x0200) wr(c, a, c->r[D5]);
        else c->r[D5] = rd(c, a);
        return 2;
    }
    case 0x9:
        switch ((op >> 8) & 0xF) {
        case 0x0: case 0x1: {                                        /* loads */
            int d = D5;
            switch (op & 0xF) {
            case 0x0: { uint16_t a = fetch(c, c->pc); c->pc = (c->pc + 1) & c->pc_mask;   /* LDS */
                        c->r[d] = rd(c, a); return 2; }
            case 0x1: { uint16_t z = rZ(c); c->r[d] = rd(c, z); setp(c, 30, (uint16_t)(z + 1)); return 2; }  /* LD Z+ */
            case 0x2: { uint16_t z = (uint16_t)(rZ(c) - 1); setp(c, 30, z); c->r[d] = rd(c, z); return 2; } /* LD -Z */
            case 0x4: case 0x5: {                                    /* LPM Rd,Z(+) */
                if (!HAS(HXE_AVR_LPMX)) return illegal(c, op);
                uint16_t z = rZ(c);
                c->r[d] = c->flash[z & (c->flash_size - 1)];
                if (op & 1) setp(c, 30, (uint16_t)(z + 1));
                return 3;
            }
            case 0x6: case 0x7: return illegal(c, op);               /* ELPM: no AVR5 part has it */
            case 0x9: { uint16_t y = rY(c); c->r[d] = rd(c, y); setp(c, 28, (uint16_t)(y + 1)); return 2; }  /* LD Y+ */
            case 0xA: { uint16_t y = (uint16_t)(rY(c) - 1); setp(c, 28, y); c->r[d] = rd(c, y); return 2; } /* LD -Y */
            case 0xC: c->r[d] = rd(c, rX(c)); return 2;                                                    /* LD X */
            case 0xD: { uint16_t x = rX(c); c->r[d] = rd(c, x); setp(c, 26, (uint16_t)(x + 1)); return 2; }  /* LD X+ */
            case 0xE: { uint16_t x = (uint16_t)(rX(c) - 1); setp(c, 26, x); c->r[d] = rd(c, x); return 2; } /* LD -X */
            case 0xF: c->r[d] = pop8(c); return 2;                                                         /* POP */
            }
            return illegal(c, op);
        }
        case 0x2: case 0x3: {                                        /* stores */
            uint8_t v = c->r[D5];
            switch (op & 0xF) {
            case 0x0: { uint16_t a = fetch(c, c->pc); c->pc = (c->pc + 1) & c->pc_mask;   /* STS */
                        wr(c, a, v); return 2; }
            case 0x1: { uint16_t z = rZ(c); wr(c, z, v); setp(c, 30, (uint16_t)(z + 1)); return 2; }   /* ST Z+ */
            case 0x2: { uint16_t z = (uint16_t)(rZ(c) - 1); setp(c, 30, z); wr(c, z, v); return 2; }  /* ST -Z */
            case 0x9: { uint16_t y = rY(c); wr(c, y, v); setp(c, 28, (uint16_t)(y + 1)); return 2; }   /* ST Y+ */
            case 0xA: { uint16_t y = (uint16_t)(rY(c) - 1); setp(c, 28, y); wr(c, y, v); return 2; }  /* ST -Y */
            case 0xC: wr(c, rX(c), v); return 2;                                                     /* ST X */
            case 0xD: { uint16_t x = rX(c); wr(c, x, v); setp(c, 26, (uint16_t)(x + 1)); return 2; }   /* ST X+ */
            case 0xE: { uint16_t x = (uint16_t)(rX(c) - 1); setp(c, 26, x); wr(c, x, v); return 2; }  /* ST -X */
            case 0xF: push8(c, v); return 2;                                                         /* PUSH */
            }
            return illegal(c, op);
        }
        case 0x4: case 0x5:
            if ((op & 0x000C) == 0x000C) {                           /* JMP (110k), CALL (111k) */
                if (!HAS(HXE_AVR_JMP)) return illegal(c, op);
                uint32_t k = ((uint32_t)(((op >> 3) & 0x3E) | (op & 1)) << 16) | fetch(c, c->pc);
                uint32_t ret = (c->pc + 1) & c->pc_mask;
                c->pc = k & c->pc_mask;
                if (op & 2) { push_pc(c, ret); shadow_call(c, ret, c->pc, false); return 4; }
                return 3;
            }
            switch (op & 0xF) {
            case 0x0: { uint8_t d = c->r[D5], r = (uint8_t)~d;       /* COM */
                        c->r[D5] = r; c->sreg |= HXE_SREG_C; c->sreg &= (uint8_t)~HXE_SREG_V; nzs(c, r); return 1; }
            case 0x1: { uint8_t d = c->r[D5], r = (uint8_t)(0 - d);  /* NEG */
                        c->r[D5] = r;
                        FL(HXE_SREG_H, (r | d) & 0x08);
                        FL(HXE_SREG_V, r == 0x80);
                        FL(HXE_SREG_C, r != 0);
                        nzs(c, r); return 1; }
            case 0x2: { uint8_t d = c->r[D5]; c->r[D5] = (uint8_t)((d << 4) | (d >> 4)); return 1; }   /* SWAP */
            case 0x3: { uint8_t r = (uint8_t)(c->r[D5] + 1); c->r[D5] = r;                         /* INC */
                        FL(HXE_SREG_V, r == 0x80); nzs(c, r); return 1; }
            case 0x5: { uint8_t d = c->r[D5], r = (uint8_t)((d >> 1) | (d & 0x80));                /* ASR */
                        c->r[D5] = r; flags_shift(c, d, r); return 1; }
            case 0x6: { uint8_t d = c->r[D5], r = (uint8_t)(d >> 1);                               /* LSR */
                        c->r[D5] = r; flags_shift(c, d, r); return 1; }
            case 0x7: { uint8_t d = c->r[D5], r = (uint8_t)((d >> 1) | ((c->sreg & HXE_SREG_C) << 7)); /* ROR */
                        c->r[D5] = r; flags_shift(c, d, r); return 1; }
            case 0xA: { uint8_t r = (uint8_t)(c->r[D5] - 1); c->r[D5] = r;                         /* DEC */
                        FL(HXE_SREG_V, r == 0x7F); nzs(c, r); return 1; }
            case 0x8:
                if ((op & 0xFF0F) == 0x9408) {                       /* BSET, BCLR (SEI, CLI, SEC...) */
                    uint8_t bit = (uint8_t)(1u << ((op >> 4) & 7));
                    if (op & 0x0080) c->sreg &= (uint8_t)~bit;
                    else { if (bit == HXE_SREG_I && !(c->sreg & HXE_SREG_I)) c->irq_hold = true; c->sreg |= bit; }
                    return 1;
                }
                switch (op) {
                case 0x9508: c->pc = pop_pc(c); shadow_ret(c); return 4;                        /* RET */
                case 0x9518: c->pc = pop_pc(c); shadow_ret(c);                                  /* RETI */
                             c->sreg |= HXE_SREG_I; c->irq_hold = true; return 4;
                case 0x9588:                                                                    /* SLEEP */
                    if (c->hooks.sleep && c->hooks.sleep(c->hooks.ctx, c)) c->state = HXE_AVR_SLEEPING;
                    return 1;
                case 0x9598:                                                                    /* BREAK */
                    if (!HAS(HXE_AVR_BREAK)) return illegal(c, op);
                    c->state = HXE_AVR_STOPPED; c->stop = HXE_AVR_STOP_BREAK;
                    c->pc = pc0;            /* stays on the BREAK, as with a debugger attached */
                    return 1;
                case 0x95A8: if (c->hooks.wdr) c->hooks.wdr(c->hooks.ctx, c); return 1;         /* WDR */
                case 0x95C8: c->r[0] = c->flash[rZ(c) & (c->flash_size - 1)]; return 3;          /* LPM */
                case 0x95E8:                                                                    /* SPM */
                    if (!HAS(HXE_AVR_SPM)) return illegal(c, op);
                    if (c->hooks.spm) c->hooks.spm(c->hooks.ctx, c);
                    return 1;
                }
                return illegal(c, op);
            case 0x9:
                switch (op) {
                case 0x9409: c->pc = rZ(c) & c->pc_mask; return 2;                              /* IJMP */
                case 0x9509: { uint32_t ret = c->pc; push_pc(c, ret); c->pc = rZ(c) & c->pc_mask;   /* ICALL */
                               shadow_call(c, ret, c->pc, false); return 3; }
                }
                return illegal(c, op);                                                          /* EIJMP, EICALL */
            }
            return illegal(c, op);
        case 0x6: case 0x7: {                                        /* ADIW, SBIW */
            int d = 24 + ((op >> 4) & 3) * 2;
            uint8_t k = (uint8_t)((op & 0xF) | ((op >> 2) & 0x30));
            uint16_t v = (uint16_t)(c->r[d] | (c->r[d + 1] << 8)), r;
            bool hi7 = c->r[d + 1] & 0x80;
            if (op & 0x0100) {
                r = (uint16_t)(v - k);
                FL(HXE_SREG_V, hi7 && !(r & 0x8000));
                FL(HXE_SREG_C, (r & 0x8000) && !hi7);
            } else {
                r = (uint16_t)(v + k);
                FL(HXE_SREG_V, !hi7 && (r & 0x8000));
                FL(HXE_SREG_C, !(r & 0x8000) && hi7);
            }
            setp(c, d, r);
            FL(HXE_SREG_N, r & 0x8000);
            FL(HXE_SREG_Z, r == 0);
            FL(HXE_SREG_S, !!(c->sreg & HXE_SREG_N) ^ !!(c->sreg & HXE_SREG_V));
            return 2;
        }
        case 0x8: case 0x9: case 0xA: case 0xB: {                    /* CBI, SBIC, SBI, SBIS */
            uint16_t a = (uint16_t)(0x20 + ((op >> 3) & 0x1F));
            uint8_t bit = (uint8_t)(1u << (op & 7));
            switch ((op >> 8) & 3) {
            case 0: wr(c, a, (uint8_t)(rd(c, a) & ~bit)); return 2;
            case 1: if (!(rd(c, a) & bit)) return 1 + skip(c); return 1;
            case 2: wr(c, a, (uint8_t)(rd(c, a) | bit)); return 2;
            default: if (rd(c, a) & bit) return 1 + skip(c); return 1;
            }
        }
        default: {                                                   /* MUL */
            if (!HAS(HXE_AVR_MUL)) return illegal(c, op);
            uint16_t p = (uint16_t)(c->r[D5] * c->r[R5]);
            setp(c, 0, p);
            flags_mul(c, p, p & 0x8000);
            return 2;
        }
        }
    case 0xB: {                                                      /* IN, OUT */
        uint16_t a = (uint16_t)(0x20 + ((op & 0xF) | ((op >> 5) & 0x30)));
        if (op & 0x0800) wr(c, a, c->r[D5]);
        else c->r[D5] = rd(c, a);
        return 1;
    }
    case 0xC: {                                                      /* RJMP */
        int k = (int16_t)(op << 4) >> 4;
        c->pc = (uint32_t)(c->pc + (uint32_t)k) & c->pc_mask;
        return 2;
    }
    case 0xD: {                                                      /* RCALL */
        int k = (int16_t)(op << 4) >> 4;
        uint32_t ret = c->pc;
        push_pc(c, ret);
        c->pc = (uint32_t)(c->pc + (uint32_t)k) & c->pc_mask;
        shadow_call(c, ret, c->pc, false);
        return 3;
    }
    case 0xE: c->r[D4] = K8; return 1;                               /* LDI (SER) */
    default:                                                         /* 0xF */
        if (!(op & 0x0800)) {                                        /* BRBS, BRBC */
            bool set = c->sreg & (1u << (op & 7));
            if (set == !(op & 0x0400)) {
                int k = (int8_t)((op >> 2) & 0xFE) >> 1;              /* 7 bits, signed */
                c->pc = (uint32_t)(c->pc + (uint32_t)k) & c->pc_mask;
                return 2;
            }
            return 1;
        }
        /* 0xFFFF is erased flash. Boards walk through it without anything to
           say: a Nano's fuses start reset 1.5 KB below Optiboot. A NOP, quietly. */
        if (op == 0xFFFF) return 1;
        if (op & 0x0008) return illegal(c, op);
        {
            int d = D5;
            uint8_t bit = (uint8_t)(1u << (op & 7));
            switch ((op >> 9) & 3) {
            case 0: if (c->sreg & HXE_SREG_T) c->r[d] |= bit; else c->r[d] &= (uint8_t)~bit; return 1;   /* BLD */
            case 1: FL(HXE_SREG_T, c->r[d] & bit); return 1;                                           /* BST */
            case 2: if (!(c->r[d] & bit)) return 1 + skip(c); return 1;                                  /* SBRC */
            default: if (c->r[d] & bit) return 1 + skip(c); return 1;                                    /* SBRS */
            }
        }
    }
}

/* the interrupt entry: 4 cycles (5 with a 3-byte PC), and 4 more to wake */
static int take_irq(hxe_avr *c) {
    int vec = __builtin_ctzll(c->irq_pending);
    int cycles = c->v->pc_bytes == 3 ? 5 : 4;
    if (c->state == HXE_AVR_SLEEPING) { c->state = HXE_AVR_RUNNING; cycles += 4; }
    uint32_t ret = c->pc;
    push_pc(c, ret);
    c->sreg &= (uint8_t)~HXE_SREG_I;
    c->pc = (c->vec_base + (uint32_t)vec * c->v->vector_words) & c->pc_mask;
    shadow_call(c, ret, c->pc, true);
    if (c->hooks.irq_ack) c->hooks.irq_ack(c->hooks.ctx, c, vec);
    return cycles;
}

int hxe_avr_step(hxe_avr *c) {
    bool hold = c->irq_hold;
    c->irq_hold = false;
    if (c->irq_pending && (c->sreg & HXE_SREG_I) && !hold) return take_irq(c);
    if (c->state != HXE_AVR_RUNNING) return 0;
    c->instructions++;
    int n = exec(c);
    n += c->stall;
    c->stall = 0;
    return n;
}

hxe_time hxe_avr_run(void *ctx, hxe_time start, hxe_time end) {
    hxe_avr *c = ctx;
    c->t = start;
    c->t_end = end;
    if (c->state == HXE_AVR_STOPPED) return start;
    while (c->t < c->t_end) {
        if (c->state == HXE_AVR_SLEEPING) {
            if (c->irq_pending && (c->sreg & HXE_SREG_I)) {
                int n = take_irq(c);
                c->cycles += (uint64_t)n;
                c->t += (hxe_time)n * c->period;
                continue;
            }
            /* asleep to the next event: whole cycles, so the clock stays in phase */
            uint64_t n = (c->t_end - c->t + c->period - 1) / c->period;
            c->cycles += n;
            c->t += n * c->period;
            break;
        }
        if (c->bp && !(c->irq_pending && (c->sreg & HXE_SREG_I) && !c->irq_hold) &&
            (c->bp[c->pc >> 3] & (1u << (c->pc & 7))) && c->stop != HXE_AVR_STOP_BREAKPOINT) {
            c->state = HXE_AVR_STOPPED;
            c->stop = HXE_AVR_STOP_BREAKPOINT;
            break;
        }
        c->stop = HXE_AVR_STOP_NONE;
        int n = hxe_avr_step(c);
        c->cycles += (uint64_t)n;
        c->t += (hxe_time)n * c->period;
        if (c->state == HXE_AVR_STOPPED) break;
        if (c->step || (c->stop_check && c->stop_check(c->stop_ctx, c))) {
            c->state = HXE_AVR_STOPPED; c->stop = HXE_AVR_STOP_STEP; break;
        }
    }
    return c->t;
}

static hxe_time avr_now(void *ctx) { return ((hxe_avr *)ctx)->t; }
static void avr_deadline(void *ctx, hxe_time t) {
    hxe_avr *c = ctx;
    if (t < c->t_end) c->t_end = t;
}

hxe_runner hxe_avr_runner(hxe_avr *c) {
    return (hxe_runner){ hxe_avr_run, avr_now, avr_deadline, c };
}
