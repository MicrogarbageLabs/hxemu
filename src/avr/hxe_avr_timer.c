/* hxe_avr_timer.c -- the 8-bit timer/counter. ATmega48/88/168/328 datasheet,
 * chapters 15 (Timer0) and 18 (Timer2). */
#include "hxe_avr_timer.h"
#include "core/hxe_log.h"

const uint16_t hxe_avr_t0_prescale[8] = { 0, 1, 8, 64, 256, 1024, 0xFFFF, 0xFFFF };
const uint16_t hxe_avr_t2_prescale[8] = { 0, 1, 8, 32, 64, 128, 256, 1024 };

enum { R_TCCRA, R_TCCRB, R_TCNT, R_OCRA, R_OCRB, R_TIMSK, R_TIFR };
enum { TOV = 1, OCFA = 2, OCFB = 4 };
#define MAX 0xFFu

/* ---- the mode ---- */

static int wgm(const hxe_avr_timer8 *t) { return (t->tccra & 3) | ((t->tccrb >> 1) & 4); }

static hxe_tm_kind kind(const hxe_avr_timer8 *t) {
    static const hxe_tm_kind k[8] = { HXE_TM_NORMAL, HXE_TM_PHASE, HXE_TM_CTC, HXE_TM_FAST,
                                      HXE_TM_RESERVED, HXE_TM_PHASE, HXE_TM_RESERVED, HXE_TM_FAST };
    return k[wgm(t)];
}

static unsigned top(const hxe_avr_timer8 *t) {
    int m = wgm(t);
    return (m == 2 || m == 5 || m == 7) ? t->ocr[0] : MAX;
}

static bool pwm(hxe_tm_kind k) { return k == HXE_TM_FAST || k == HXE_TM_PHASE; }

static unsigned com(const hxe_avr_timer8 *t, int u) { return (t->tccra >> (u ? 4 : 6)) & 3; }

/* ---- interrupts and pins ---- */

static void irqs(hxe_avr_timer8 *t) {
    uint8_t live = t->tifr & t->timsk;
    hxe_avr_irq(t->cpu, t->vec_ovf, live & TOV);
    hxe_avr_irq(t->cpu, t->vec_compa, live & OCFA);
    hxe_avr_irq(t->cpu, t->vec_compb, live & OCFB);
}

static int oc_override(void *ctx, int bit) {
    hxe_avr_timer8 *t = ctx;
    int u = -1;
    for (int i = 0; i < 2; i++) if (t->oc_port[i] && t->oc_bit[i] == bit) u = i;
    if (u < 0) return -1;
    unsigned c = com(t, u);
    if (c == 0) return -1;
    hxe_tm_kind k = kind(t);
    /* COMx = 1 in PWM modes: OCxA toggles when WGM2 is set, otherwise the port has it */
    if (c == 1 && pwm(k) && !(u == 0 && (t->tccrb & 0x08))) return -1;
    /* the compare output reaches the pin only through its DDR bit */
    if (!(t->oc_port[u]->ddr & (1u << bit))) return -1;
    return t->oc[u];
}

static void set_oc(hxe_avr_timer8 *t, int u, bool v) {
    if (t->oc[u] == v) return;
    t->oc[u] = v;
    if (t->oc_port[u]) hxe_avr_port_refresh(t->oc_port[u], t->oc_bit[u]);
}

/* a match on unit u; up says the counter was counting up (phase correct) */
static void match_output(hxe_avr_timer8 *t, int u, bool up) {
    unsigned c = com(t, u);
    hxe_tm_kind k = kind(t);
    if (!c) return;
    if (!pwm(k) || c == 1) { if (c == 1) set_oc(t, u, !t->oc[u]); else set_oc(t, u, c == 3); return; }
    if (k == HXE_TM_FAST) set_oc(t, u, c == 3);            /* 2: clear on match, 3: set */
    else set_oc(t, u, (c == 3) == up);                     /* 2: clear counting up, set counting down */
}

static void bottom_output(hxe_avr_timer8 *t) {
    if (kind(t) != HXE_TM_FAST) return;
    for (int u = 0; u < 2; u++) {
        unsigned c = com(t, u);
        if (c >= 2) set_oc(t, u, c == 2);                  /* 2: set at BOTTOM, 3: clear */
    }
}

/* ---- the counter ---- */

static uint64_t edge_at(const hxe_avr_timer8 *t, hxe_time when) { return when / t->period; }

/* advance n edges with no side effects (between event edges) */
static void advance(hxe_avr_timer8 *t, uint64_t n) {
    if (!n) return;
    hxe_tm_kind k = kind(t);
    unsigned tp = top(t);
    if (k == HXE_TM_PHASE) {
        if (tp == 0) { t->count = 0; return; }
        unsigned c = t->count > tp ? tp : t->count;        /* above TOP after a change: from TOP */
        uint64_t q = (t->dir >= 0 && c < tp) ? c : 2u * tp - c;
        q = (q + n) % (2u * tp);
        if (q < tp) { t->count = (uint8_t)q; t->dir = 1; }
        else { t->count = (uint8_t)(2u * tp - q); t->dir = -1; }
        return;
    }
    unsigned c = t->count;
    unsigned wrap = c <= tp ? tp : MAX;
    if (n <= wrap - c) { t->count = (uint8_t)(c + n); return; }
    n -= wrap - c + 1;
    t->count = (uint8_t)(n % (tp + 1u));
}

/* the effects of one edge, from the count before it */
static void apply_edge(hxe_avr_timer8 *t) {
    hxe_tm_kind k = kind(t);
    unsigned tp = top(t), c = t->count;
    uint8_t flags = 0;
    if (k == HXE_TM_PHASE) {
        unsigned n;
        bool up = t->dir >= 0 && c < tp;
        if (up) { n = c + 1; if (n >= tp) t->dir = -1; }
        else { n = c ? c - 1 : 0; if (n == 0) t->dir = 1; }
        t->count = (uint8_t)n;
        if (n == tp) { t->ocr[0] = t->ocr_buf[0]; t->ocr[1] = t->ocr_buf[1]; }   /* updated at TOP */
        for (int u = 0; u < 2; u++)
            if (n == t->ocr[u]) { flags |= u ? OCFB : OCFA; match_output(t, u, up); }
        if (n == 0) flags |= TOV;
    } else {
        unsigned wrap = c <= tp ? tp : MAX;
        for (int u = 0; u < 2; u++)
            if (c == t->ocr[u]) { flags |= u ? OCFB : OCFA; match_output(t, u, true); }
        if (c == wrap) {
            t->count = 0;
            if (k != HXE_TM_CTC || c == MAX) flags |= TOV;
            if (k == HXE_TM_FAST) { t->ocr[0] = t->ocr_buf[0]; t->ocr[1] = t->ocr_buf[1]; bottom_output(t); }
        } else {
            t->count = (uint8_t)(c + 1);
        }
    }
    if (flags) { t->tifr |= flags; irqs(t); }
}

/* edges from the current count until the next edge with an effect */
static uint64_t up_dist(unsigned c, unsigned v, unsigned wrap, unsigned tp) {
    if (v >= c && v <= wrap) return v - c + 1u;
    if (v <= tp) return (wrap - c + 1u) + v + 1u;
    return UINT64_MAX;
}

static uint64_t next_dist(const hxe_avr_timer8 *t) {
    hxe_tm_kind k = kind(t);
    unsigned tp = top(t), c = t->count;
    if (k == HXE_TM_PHASE) {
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
    unsigned wrap = c <= tp ? tp : MAX;
    uint64_t best = wrap - c + 1u;                        /* the wrap always has an effect */
    for (int u = 0; u < 2; u++) {
        uint64_t d = up_dist(c, t->ocr[u], wrap, tp);
        if (d < best) best = d;
    }
    return best;
}

/* bring the counter to time when, never past the pending event's edge */
static void sync(hxe_avr_timer8 *t, hxe_time when) {
    if (!t->period) return;
    uint64_t e = edge_at(t, when);
    if (hxe_event_pending(&t->ev) && e >= t->ev_edge) e = t->ev_edge - 1;
    if (e > t->edge) { advance(t, e - t->edge); t->edge = e; }
}

static void reschedule(hxe_avr_timer8 *t) {
    hxe_sched_cancel(t->sched, &t->ev);
    if (!t->period || kind(t) == HXE_TM_RESERVED) return;
    uint64_t d = next_dist(t);
    if (d == UINT64_MAX) return;
    t->ev_edge = t->edge + d;
    hxe_sched_at(t->sched, &t->ev, t->ev_edge * t->period);
}

static void on_edge(void *ctx, hxe_time when) {
    hxe_avr_timer8 *t = ctx;
    uint64_t e = t->ev_edge;
    (void)when;
    if (e > t->edge + 1) advance(t, e - 1 - t->edge);
    apply_edge(t);
    t->edge = e;
    reschedule(t);
}

/* the clock select changed: settle at the old rate, continue at the new */
static void set_clock(hxe_avr_timer8 *t, hxe_time now) {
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

uint8_t hxe_avr_timer8_count(hxe_avr_timer8 *t) {
    sync(t, hxe_sched_now(t->sched));
    return t->count;
}

/* ---- registers ---- */

static uint8_t tm_read(void *dev, unsigned reg, const hxe_access *a) {
    hxe_avr_timer8 *t = dev;
    (void)a;
    switch (reg) {
    case R_TCCRA: return t->tccra;
    case R_TCCRB: return t->tccrb & 0x0F;                  /* FOC bits read as 0 */
    case R_TCNT:  return hxe_avr_timer8_count(t);
    case R_OCRA:  return pwm(kind(t)) ? t->ocr_buf[0] : t->ocr[0];
    case R_OCRB:  return pwm(kind(t)) ? t->ocr_buf[1] : t->ocr[1];
    case R_TIMSK: return t->timsk;
    default:      return t->tifr;
    }
}

static void tm_write(void *dev, unsigned reg, uint8_t v, const hxe_access *a) {
    hxe_avr_timer8 *t = dev;
    (void)a;
    hxe_time now = hxe_sched_now(t->sched);
    sync(t, now);
    switch (reg) {
    case R_TCCRA:
        t->tccra = v & 0xF3;
        break;
    case R_TCCRB:
        if (!pwm(kind(t))) {                               /* FOCxA, FOCxB: a forced match, no flag */
            if (v & 0x80) match_output(t, 0, true);
            if (v & 0x40) match_output(t, 1, true);
        }
        t->tccrb = v & 0x0F;
        set_clock(t, now);
        break;
    case R_TCNT:
        t->count = v;
        break;
    case R_OCRA: case R_OCRB: {
        int u = reg == R_OCRB;
        t->ocr_buf[u] = v;
        if (!pwm(kind(t))) t->ocr[u] = v;
        break;
    }
    case R_TIMSK:
        t->timsk = v & 7;
        irqs(t);
        break;
    default:
        t->tifr &= (uint8_t)~(v & 7);                      /* write 1 to clear */
        irqs(t);
        break;
    }
    if (!pwm(kind(t))) { t->ocr[0] = t->ocr_buf[0]; t->ocr[1] = t->ocr_buf[1]; }
    for (int u = 0; u < 2; u++) if (t->oc_port[u]) hxe_avr_port_refresh(t->oc_port[u], t->oc_bit[u]);
    reschedule(t);
}

void hxe_avr_timer8_ack(hxe_avr_timer8 *t, int vec) {
    if (vec == t->vec_ovf) t->tifr &= (uint8_t)~TOV;
    else if (vec == t->vec_compa) t->tifr &= (uint8_t)~OCFA;
    else if (vec == t->vec_compb) t->tifr &= (uint8_t)~OCFB;
    else return;
    irqs(t);
}

void hxe_avr_timer8_init(hxe_avr_timer8 *t, const char *name, hxe_avr *cpu, hxe_space *data,
                         uint16_t tifr, uint16_t tccra, uint16_t timsk, const uint16_t *prescale,
                         int vec_compa, int vec_compb, int vec_ovf,
                         hxe_avr_port *oca_port, int oca_bit, hxe_avr_port *ocb_port, int ocb_bit) {
    *t = (hxe_avr_timer8){ .name = name, .cpu = cpu, .sched = cpu->sched, .prescale = prescale,
                           .vec_compa = vec_compa, .vec_compb = vec_compb, .vec_ovf = vec_ovf,
                           .oc_port = { oca_port, ocb_port }, .oc_bit = { oca_bit, ocb_bit }, .dir = 1 };
    hxe_event_init(&t->ev, on_edge, t);
    hxe_space_map_io(data, tccra,     name[5] == '0' ? "TCCR0A" : "TCCR2A", tm_read, tm_write, t, R_TCCRA);
    hxe_space_map_io(data, tccra + 1, name[5] == '0' ? "TCCR0B" : "TCCR2B", tm_read, tm_write, t, R_TCCRB);
    hxe_space_map_io(data, tccra + 2, name[5] == '0' ? "TCNT0"  : "TCNT2",  tm_read, tm_write, t, R_TCNT);
    hxe_space_map_io(data, tccra + 3, name[5] == '0' ? "OCR0A"  : "OCR2A",  tm_read, tm_write, t, R_OCRA);
    hxe_space_map_io(data, tccra + 4, name[5] == '0' ? "OCR0B"  : "OCR2B",  tm_read, tm_write, t, R_OCRB);
    hxe_space_map_io(data, timsk,     name[5] == '0' ? "TIMSK0" : "TIMSK2", tm_read, tm_write, t, R_TIMSK);
    hxe_space_map_io(data, tifr,      name[5] == '0' ? "TIFR0"  : "TIFR2",  tm_read, tm_write, t, R_TIFR);
    for (int u = 0; u < 2; u++)
        if (t->oc_port[u]) hxe_avr_port_override(t->oc_port[u], t->oc_bit[u], oc_override, t);
}
