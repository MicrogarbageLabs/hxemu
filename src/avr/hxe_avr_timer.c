/* hxe_avr_timer.c -- the timer/counters. ATmega48/88/168/328 datasheet,
 * chapters 15 (Timer0), 16 (Timer1) and 18 (Timer2). */
#include "hxe_avr_timer.h"
#include "core/hxe_log.h"

#include <stdio.h>

const uint16_t hxe_avr_t0_prescale[8] = { 0, 1, 8, 64, 256, 1024, 0xFFFF, 0xFFFF };
const uint16_t hxe_avr_t2_prescale[8] = { 0, 1, 8, 32, 64, 128, 256, 1024 };

enum { R_TCCRA, R_TCCRB, R_TCCRC, R_TCNTL, R_TCNTH, R_ICRL, R_ICRH, R_OCRAL, R_OCRAH, R_OCRBL, R_OCRBH,
       R_TIMSK, R_TIFR, R_COUNT };
enum { TOV = 0x01, OCFA = 0x02, OCFB = 0x04, ICF = 0x20 };

/* ---- the mode ---- */

typedef struct { hxe_tm_kind kind; hxe_tm_top top; uint16_t fixed; } mode;

static int wgm(const hxe_avr_timer *t) {
    return t->wide ? (t->tccra & 3) | ((t->tccrb >> 1) & 0x0C) : (t->tccra & 3) | ((t->tccrb >> 1) & 4);
}

static mode get_mode(const hxe_avr_timer *t) {
    static const mode m8[8] = {
        { HXE_TM_NORMAL, HXE_TOP_FIXED, 0xFF }, { HXE_TM_PHASE, HXE_TOP_FIXED, 0xFF },
        { HXE_TM_CTC, HXE_TOP_OCRA, 0 },        { HXE_TM_FAST, HXE_TOP_FIXED, 0xFF },
        { HXE_TM_RESERVED, HXE_TOP_FIXED, 0xFF }, { HXE_TM_PHASE, HXE_TOP_OCRA, 0 },
        { HXE_TM_RESERVED, HXE_TOP_FIXED, 0xFF }, { HXE_TM_FAST, HXE_TOP_OCRA, 0 } };
    static const mode m16[16] = {
        { HXE_TM_NORMAL, HXE_TOP_FIXED, 0xFFFF },
        { HXE_TM_PHASE, HXE_TOP_FIXED, 0x00FF }, { HXE_TM_PHASE, HXE_TOP_FIXED, 0x01FF }, { HXE_TM_PHASE, HXE_TOP_FIXED, 0x03FF },
        { HXE_TM_CTC, HXE_TOP_OCRA, 0 },
        { HXE_TM_FAST, HXE_TOP_FIXED, 0x00FF }, { HXE_TM_FAST, HXE_TOP_FIXED, 0x01FF }, { HXE_TM_FAST, HXE_TOP_FIXED, 0x03FF },
        { HXE_TM_PHASE_FREQ, HXE_TOP_ICR, 0 }, { HXE_TM_PHASE_FREQ, HXE_TOP_OCRA, 0 },
        { HXE_TM_PHASE, HXE_TOP_ICR, 0 }, { HXE_TM_PHASE, HXE_TOP_OCRA, 0 },
        { HXE_TM_CTC, HXE_TOP_ICR, 0 }, { HXE_TM_RESERVED, HXE_TOP_FIXED, 0xFFFF },
        { HXE_TM_FAST, HXE_TOP_ICR, 0 }, { HXE_TM_FAST, HXE_TOP_OCRA, 0 } };
    return t->wide ? m16[wgm(t)] : m8[wgm(t)];
}

static unsigned top_of(const hxe_avr_timer *t, mode m) {
    switch (m.top) {
    case HXE_TOP_OCRA: return t->ocr[0];
    case HXE_TOP_ICR:  return t->icr;
    default:           return m.fixed;
    }
}

static bool pwm(hxe_tm_kind k) { return k == HXE_TM_FAST || k == HXE_TM_PHASE || k == HXE_TM_PHASE_FREQ; }
static bool updown(hxe_tm_kind k) { return k == HXE_TM_PHASE || k == HXE_TM_PHASE_FREQ; }

static unsigned com(const hxe_avr_timer *t, int u) { return (t->tccra >> (u ? 4 : 6)) & 3; }

/* COMxA = 1 in a PWM mode toggles OCxA in the modes the datasheet names (TOP from OCRxA, mostly) */
static bool toggle_ok(const hxe_avr_timer *t) {
    if (!t->wide) return t->tccrb & 0x08;
    int w = wgm(t);
    return w == 9 || w == 11 || w == 14 || w == 15;
}

/* ---- interrupts and pins ---- */

static void irqs(hxe_avr_timer *t) {
    uint8_t live = t->tifr & t->timsk;
    hxe_avr_irq(t->cpu, t->vec_ovf, live & TOV);
    hxe_avr_irq(t->cpu, t->vec_compa, live & OCFA);
    hxe_avr_irq(t->cpu, t->vec_compb, live & OCFB);
    if (t->vec_capt) hxe_avr_irq(t->cpu, t->vec_capt, live & ICF);
}

static int oc_override(void *ctx, int bit) {
    struct hxe_avr_timer_oc *o = ctx;              /* one per unit: OCxA and OCxB may share a bit number */
    hxe_avr_timer *t = o->t;
    int u = o->u;
    unsigned c = com(t, u);
    if (c == 0) return -1;
    if (c == 1 && pwm(get_mode(t).kind) && !(u == 0 && toggle_ok(t))) return -1;
    /* the compare output reaches the pin only through its DDR bit */
    if (!(t->oc_port[u]->ddr & (1u << bit))) return -1;
    return t->oc[u];
}

static void set_oc(hxe_avr_timer *t, int u, bool v) {
    if (t->oc[u] == v) return;
    t->oc[u] = v;
    if (t->oc_port[u]) hxe_avr_port_refresh(t->oc_port[u], t->oc_bit[u]);
}

/* a match on unit u; up says the counter was counting up (the up-down modes) */
static void match_output(hxe_avr_timer *t, int u, bool up, hxe_tm_kind k) {
    unsigned c = com(t, u);
    if (!c) return;
    if (!pwm(k) || c == 1) { if (c == 1) set_oc(t, u, !t->oc[u]); else set_oc(t, u, c == 3); return; }
    if (k == HXE_TM_FAST) set_oc(t, u, c == 3);            /* 2: clear on match, 3: set */
    else set_oc(t, u, (c == 3) == up);                     /* 2: clear counting up, set counting down */
}

static void bottom_output(hxe_avr_timer *t) {
    for (int u = 0; u < 2; u++) {
        unsigned c = com(t, u);
        if (c >= 2) set_oc(t, u, c == 2);                  /* fast PWM; 2: set at BOTTOM, 3: clear */
    }
}

static void load_ocr(hxe_avr_timer *t) { t->ocr[0] = t->ocr_buf[0]; t->ocr[1] = t->ocr_buf[1]; }

/* ---- the counter ---- */

/* advance n edges with no side effects (between event edges) */
static void advance(hxe_avr_timer *t, uint64_t n) {
    if (!n) return;
    mode m = get_mode(t);
    unsigned tp = top_of(t, m);
    if (updown(m.kind)) {
        if (tp == 0) { t->count = 0; return; }
        unsigned c = t->count > tp ? tp : t->count;        /* above TOP after a change: from TOP */
        uint64_t q = (t->dir >= 0 && c < tp) ? c : 2u * tp - c;
        q = (q + n) % (2u * tp);
        if (q < tp) { t->count = (uint16_t)q; t->dir = 1; }
        else { t->count = (uint16_t)(2u * tp - q); t->dir = -1; }
        return;
    }
    unsigned c = t->count;
    unsigned wrap = c <= tp ? tp : t->max;
    if (n <= wrap - c) { t->count = (uint16_t)(c + n); return; }
    n -= wrap - c + 1;
    t->count = (uint16_t)(n % (tp + 1u));
}

/* the effects of one edge, from the count before it */
static void apply_edge(hxe_avr_timer *t) {
    mode m = get_mode(t);
    unsigned tp = top_of(t, m), c = t->count;
    uint8_t flags = 0;
    if (updown(m.kind)) {
        unsigned n;
        bool up = t->dir >= 0 && c < tp;
        if (up) { n = c + 1; if (n >= tp) t->dir = -1; }
        else { n = c ? c - 1 : 0; if (n == 0) t->dir = 1; }
        t->count = (uint16_t)n;
        if (n == tp) {
            if (m.kind == HXE_TM_PHASE) load_ocr(t);       /* phase correct: OCR updated at TOP */
            if (m.top == HXE_TOP_ICR) flags |= ICF;
        }
        if (n == 0 && m.kind == HXE_TM_PHASE_FREQ) load_ocr(t);   /* phase and frequency correct: at BOTTOM */
        for (int u = 0; u < 2; u++)
            if (n == t->ocr[u]) { flags |= u ? OCFB : OCFA; match_output(t, u, up, m.kind); }
        if (n == 0) flags |= TOV;
    } else {
        unsigned wrap = c <= tp ? tp : t->max;
        for (int u = 0; u < 2; u++)
            if (c == t->ocr[u]) { flags |= u ? OCFB : OCFA; match_output(t, u, true, m.kind); }
        if (c == wrap) {
            t->count = 0;
            if (m.kind != HXE_TM_CTC || c == t->max) flags |= TOV;
            if (m.top == HXE_TOP_ICR && c == tp) flags |= ICF;
            if (m.kind == HXE_TM_FAST) { load_ocr(t); bottom_output(t); }
        } else {
            t->count = (uint16_t)(c + 1);
        }
    }
    if (flags) {
        uint8_t rising = flags & (uint8_t)~t->tifr;
        t->tifr |= flags;
        irqs(t);
        if (rising && t->on_flags) t->on_flags(t->on_flags_ctx, rising, hxe_sched_now(t->sched));
    }
}

/* edges from the current count until the next edge with an effect */
static uint64_t up_dist(unsigned c, unsigned v, unsigned wrap, unsigned tp) {
    if (v >= c && v <= wrap) return v - c + 1u;
    if (v <= tp) return (wrap - c + 1u) + v + 1u;
    return UINT64_MAX;
}

static uint64_t next_dist(const hxe_avr_timer *t) {
    mode m = get_mode(t);
    unsigned tp = top_of(t, m), c = t->count;
    if (updown(m.kind)) {
        if (tp == 0) return UINT64_MAX;
        uint64_t period = 2u * tp;
        if (c > tp) c = tp;
        uint64_t q = (t->dir >= 0 && c < tp) ? c : 2u * tp - c;
        uint64_t best = UINT64_MAX;
        unsigned targets[4] = { 0, tp, t->ocr[0], t->ocr[1] };
        for (int i = 0; i < 4; i++) {
            unsigned v = targets[i];
            if (v > tp) continue;
            uint64_t qs[2] = { v, 2u * tp - v };
            for (int j = 0; j < 2; j++) {
                uint64_t d = (qs[j] + period - q) % period;
                if (d == 0) d = period;
                if (d < best) best = d;
            }
        }
        return best;
    }
    unsigned wrap = c <= tp ? tp : t->max;
    uint64_t best = wrap - c + 1u;                        /* the wrap always has an effect */
    for (int u = 0; u < 2; u++) {
        uint64_t d = up_dist(c, t->ocr[u], wrap, tp);
        if (d < best) best = d;
    }
    return best;
}

/* bring the counter to time when, never past the pending event's edge */
static void sync(hxe_avr_timer *t, hxe_time when) {
    if (!t->period) return;
    uint64_t e = when / t->period;
    if (hxe_event_pending(&t->ev) && e >= t->ev_edge) e = t->ev_edge - 1;
    if (e > t->edge) { advance(t, e - t->edge); t->edge = e; }
}

static void reschedule(hxe_avr_timer *t) {
    hxe_sched_cancel(t->sched, &t->ev);
    if (!t->period || get_mode(t).kind == HXE_TM_RESERVED) return;
    uint64_t d = next_dist(t);
    if (d == UINT64_MAX) return;
    t->ev_edge = t->edge + d;
    hxe_sched_at(t->sched, &t->ev, t->ev_edge * t->period);
}

static void on_edge(void *ctx, hxe_time when) {
    hxe_avr_timer *t = ctx;
    uint64_t e = t->ev_edge;
    (void)when;
    if (e > t->edge + 1) advance(t, e - 1 - t->edge);
    apply_edge(t);
    t->edge = e;
    reschedule(t);
}

/* the clock select changed: settle at the old rate, continue at the new */
static void set_clock(hxe_avr_timer *t, hxe_time now) {
    uint16_t div = t->prescale[t->tccrb & 7];
    if (div == 0xFFFF) {
        if (!t->ext_reported) {
            hxe_log(HXE_WARN, "%s: clocking from the T pin isn't modelled; the timer stops", t->name);
            t->ext_reported = true;
        }
        div = 0;
    }
    hxe_time p = div ? (hxe_time)div * t->cpu->period : 0;
    if (p == t->period) return;
    t->period = p;
    if (p) t->edge = now / p;
}

uint16_t hxe_avr_timer_count(hxe_avr_timer *t) {
    sync(t, hxe_sched_now(t->sched));
    return t->count;
}

/* ---- registers ---- */

static uint8_t tm_read(void *dev, unsigned reg, const hxe_access *a) {
    hxe_avr_timer *t = dev;
    bool pw = pwm(get_mode(t).kind);
    switch (reg) {
    case R_TCCRA: return t->tccra;
    case R_TCCRB: return t->wide ? t->tccrb : (t->tccrb & 0x0F);   /* FOC bits read as 0 */
    case R_TCCRC: return 0;
    case R_TCNTL: {
        uint16_t v = hxe_avr_timer_count(t);
        if (t->wide && !a->debug) t->temp = (uint8_t)(v >> 8);   /* reading the low byte latches the high one */
        return (uint8_t)v;
    }
    case R_TCNTH: return a->debug ? (uint8_t)(hxe_avr_timer_count(t) >> 8) : t->temp;
    case R_ICRL:  if (!a->debug) t->temp = (uint8_t)(t->icr >> 8); return (uint8_t)t->icr;
    case R_ICRH:  return a->debug ? (uint8_t)(t->icr >> 8) : t->temp;
    /* OCRs read without TEMP; in the PWM modes, the buffered value */
    case R_OCRAL: return (uint8_t)(pw ? t->ocr_buf[0] : t->ocr[0]);
    case R_OCRAH: return (uint8_t)((pw ? t->ocr_buf[0] : t->ocr[0]) >> 8);
    case R_OCRBL: return (uint8_t)(pw ? t->ocr_buf[1] : t->ocr[1]);
    case R_OCRBH: return (uint8_t)((pw ? t->ocr_buf[1] : t->ocr[1]) >> 8);
    case R_TIMSK: return t->timsk;
    default:      return t->tifr;
    }
}

static void force(hxe_avr_timer *t, uint8_t v) {             /* FOCxA, FOCxB: a forced match, no flag */
    hxe_tm_kind k = get_mode(t).kind;
    if (pwm(k)) return;
    if (v & 0x80) match_output(t, 0, true, k);
    if (v & 0x40) match_output(t, 1, true, k);
}

static void tm_write(void *dev, unsigned reg, uint8_t v, const hxe_access *a) {
    hxe_avr_timer *t = dev;
    (void)a;
    hxe_time now = hxe_sched_now(t->sched);
    sync(t, now);
    uint8_t flagmask = t->wide ? (TOV | OCFA | OCFB | ICF) : (TOV | OCFA | OCFB);
    /* a 16-bit write: the high byte waits in TEMP, the low byte writes both */
    uint16_t v16 = t->wide ? (uint16_t)(t->temp << 8 | v) : v;
    switch (reg) {
    case R_TCCRA:
        t->tccra = v & 0xF3;
        break;
    case R_TCCRB:
        if (!t->wide) force(t, v);
        t->tccrb = t->wide ? (v & 0xDF) : (v & 0x0F);
        set_clock(t, now);
        break;
    case R_TCCRC:
        force(t, v);
        break;
    case R_TCNTH: case R_ICRH: case R_OCRAH: case R_OCRBH:
        t->temp = v;
        break;
    case R_TCNTL:
        t->count = v16;
        break;
    case R_ICRL:
        t->icr = v16;
        break;
    case R_OCRAL: case R_OCRBL:
        t->ocr_buf[reg == R_OCRBL] = v16;
        break;
    case R_TIMSK:
        t->timsk = v & flagmask;
        irqs(t);
        break;
    default:
        t->tifr &= (uint8_t)~(v & flagmask);               /* write 1 to clear */
        irqs(t);
        break;
    }
    if (!pwm(get_mode(t).kind)) load_ocr(t);               /* written straight through */
    for (int u = 0; u < 2; u++) if (t->oc_port[u]) hxe_avr_port_refresh(t->oc_port[u], t->oc_bit[u]);
    reschedule(t);
}

void hxe_avr_timer_ack(hxe_avr_timer *t, int vec) {
    if (vec == t->vec_ovf) t->tifr &= (uint8_t)~TOV;
    else if (vec == t->vec_compa) t->tifr &= (uint8_t)~OCFA;
    else if (vec == t->vec_compb) t->tifr &= (uint8_t)~OCFB;
    else if (t->vec_capt && vec == t->vec_capt) t->tifr &= (uint8_t)~ICF;
    else return;
    irqs(t);
}

static void common_init(hxe_avr_timer *t, int n, bool wide, hxe_avr *cpu, const uint16_t *prescale,
                        hxe_avr_port *oca_port, int oca_bit, hxe_avr_port *ocb_port, int ocb_bit) {
    *t = (hxe_avr_timer){ .cpu = cpu, .sched = cpu->sched, .wide = wide, .max = wide ? 0xFFFF : 0xFF,
                          .prescale = prescale, .oc_port = { oca_port, ocb_port }, .oc_bit = { oca_bit, ocb_bit },
                          .dir = 1 };
    snprintf(t->name, sizeof t->name, "TIMER%d", n);
    hxe_event_init(&t->ev, on_edge, t);
}

static void map(hxe_avr_timer *t, hxe_space *data, uint16_t addr, unsigned reg, const char *fmt, int n) {
    snprintf(t->rname[reg], sizeof t->rname[0], fmt, n);
    hxe_space_map_io(data, addr, t->rname[reg], tm_read, tm_write, t, reg);
}

static void attach_pins(hxe_avr_timer *t) {
    for (int u = 0; u < 2; u++) {
        t->oc_ctx[u].t = t;
        t->oc_ctx[u].u = u;
        if (t->oc_port[u]) hxe_avr_port_override(t->oc_port[u], t->oc_bit[u], oc_override, &t->oc_ctx[u]);
    }
}

void hxe_avr_timer8_init(hxe_avr_timer *t, int n, hxe_avr *cpu, hxe_space *data,
                         uint16_t tifr, uint16_t tccra, uint16_t timsk, const uint16_t *prescale,
                         int vec_compa, int vec_compb, int vec_ovf,
                         hxe_avr_port *oca_port, int oca_bit, hxe_avr_port *ocb_port, int ocb_bit) {
    common_init(t, n, false, cpu, prescale, oca_port, oca_bit, ocb_port, ocb_bit);
    t->vec_compa = vec_compa; t->vec_compb = vec_compb; t->vec_ovf = vec_ovf;
    map(t, data, tccra,     R_TCCRA, "TCCR%dA", n);
    map(t, data, tccra + 1, R_TCCRB, "TCCR%dB", n);
    map(t, data, tccra + 2, R_TCNTL, "TCNT%d", n);
    map(t, data, tccra + 3, R_OCRAL, "OCR%dA", n);
    map(t, data, tccra + 4, R_OCRBL, "OCR%dB", n);
    map(t, data, timsk,     R_TIMSK, "TIMSK%d", n);
    map(t, data, tifr,      R_TIFR,  "TIFR%d", n);
    attach_pins(t);
}

void hxe_avr_timer16_init(hxe_avr_timer *t, int n, hxe_avr *cpu, hxe_space *data,
                          uint16_t tifr, uint16_t tccra, uint16_t timsk, const uint16_t *prescale,
                          int vec_capt, int vec_compa, int vec_compb, int vec_ovf,
                          hxe_avr_port *oca_port, int oca_bit, hxe_avr_port *ocb_port, int ocb_bit) {
    common_init(t, n, true, cpu, prescale, oca_port, oca_bit, ocb_port, ocb_bit);
    t->vec_capt = vec_capt; t->vec_compa = vec_compa; t->vec_compb = vec_compb; t->vec_ovf = vec_ovf;
    map(t, data, tccra,      R_TCCRA, "TCCR%dA", n);
    map(t, data, tccra + 1,  R_TCCRB, "TCCR%dB", n);
    map(t, data, tccra + 2,  R_TCCRC, "TCCR%dC", n);
    map(t, data, tccra + 4,  R_TCNTL, "TCNT%dL", n);
    map(t, data, tccra + 5,  R_TCNTH, "TCNT%dH", n);
    map(t, data, tccra + 6,  R_ICRL,  "ICR%dL", n);
    map(t, data, tccra + 7,  R_ICRH,  "ICR%dH", n);
    map(t, data, tccra + 8,  R_OCRAL, "OCR%dAL", n);
    map(t, data, tccra + 9,  R_OCRAH, "OCR%dAH", n);
    map(t, data, tccra + 10, R_OCRBL, "OCR%dBL", n);
    map(t, data, tccra + 11, R_OCRBH, "OCR%dBH", n);
    map(t, data, timsk,      R_TIMSK, "TIMSK%d", n);
    map(t, data, tifr,       R_TIFR,  "TIFR%d", n);
    attach_pins(t);
}

void hxe_avr_timer_reset(hxe_avr_timer *t) {
    hxe_sched_cancel(t->sched, &t->ev);
    t->tccra = t->tccrb = t->timsk = t->tifr = 0;
    t->ocr[0] = t->ocr[1] = t->ocr_buf[0] = t->ocr_buf[1] = t->icr = t->count = 0;
    t->temp = 0;
    t->dir = 1;
    t->period = 0;
    t->edge = 0;
    irqs(t);
    for (int u = 0; u < 2; u++) {
        t->oc[u] = false;
        if (t->oc_port[u]) hxe_avr_port_refresh(t->oc_port[u], t->oc_bit[u]);
    }
}
