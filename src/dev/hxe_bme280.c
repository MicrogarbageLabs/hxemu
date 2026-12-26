/* hxe_bme280.c -- BME280 datasheet (BST-BME280-DS002), sections 3, 4 and 5. */
#include "hxe_bme280.h"
#include "core/hxe_log.h"

#include <string.h>

enum { R_ID = 0xD0, R_RESET = 0xE0, R_CTRL_HUM = 0xF2, R_STATUS = 0xF3, R_CTRL_MEAS = 0xF4,
       R_CONFIG = 0xF5, R_DATA = 0xF7 };

/* the BMP280 datasheet's worked example (temperature, pressure) and a part's
 * humidity calibration */
const hxe_bme280_calib hxe_bme280_typical = {
    .T1 = 27504, .T2 = 26435, .T3 = -1000,
    .P1 = 36477, .P2 = -10685, .P3 = 3024, .P4 = 2855, .P5 = 140, .P6 = -7, .P7 = 15500,
    .P8 = -14600, .P9 = 6000,
    .H1 = 75, .H2 = 362, .H3 = 0, .H4 = 313, .H5 = 50, .H6 = 30,
};

/* ---- the compensation formulas, written with multiplications where the
 * datasheet shifts signed values left (undefined in C for negative ones) ---- */

int32_t hxe_bme280_comp_t(const hxe_bme280_calib *c, int32_t adc_t, int32_t *t_fine) {
    int32_t var1 = (((adc_t >> 3) - (int32_t)c->T1 * 2) * (int32_t)c->T2) >> 11;
    int32_t d = (adc_t >> 4) - (int32_t)c->T1;
    int32_t var2 = (((d * d) >> 12) * (int32_t)c->T3) >> 14;
    int32_t tf = var1 + var2;
    if (t_fine) *t_fine = tf;
    return (tf * 5 + 128) >> 8;
}

uint32_t hxe_bme280_comp_p(const hxe_bme280_calib *c, int32_t adc_p, int32_t t_fine) {
    int64_t var1 = (int64_t)t_fine - 128000;
    int64_t var2 = var1 * var1 * (int64_t)c->P6;
    var2 = var2 + var1 * (int64_t)c->P5 * 131072;
    var2 = var2 + (int64_t)c->P4 * 34359738368LL;
    var1 = ((var1 * var1 * (int64_t)c->P3) >> 8) + var1 * (int64_t)c->P2 * 4096;
    var1 = ((140737488355328LL + var1) * (int64_t)c->P1) >> 33;
    if (var1 == 0) return 0;
    int64_t p = 1048576 - adc_p;
    p = ((p * 2147483648LL - var2) * 3125) / var1;
    var1 = ((int64_t)c->P9 * (p >> 13) * (p >> 13)) >> 25;
    var2 = ((int64_t)c->P8 * p) >> 19;
    p = ((p + var1 + var2) >> 8) + (int64_t)c->P7 * 16;
    return (uint32_t)p;
}

uint32_t hxe_bme280_comp_h(const hxe_bme280_calib *c, int32_t adc_h, int32_t t_fine) {
    int32_t v = t_fine - 76800;
    int32_t a = ((adc_h * 16384 - (int32_t)c->H4 * 1048576 - (int32_t)c->H5 * v) + 16384) >> 15;
    int32_t b = (((((v * (int32_t)c->H6) >> 10) * (((v * (int32_t)c->H3) >> 11) + 32768)) >> 10) + 2097152);
    b = (b * (int32_t)c->H2 + 8192) >> 14;
    v = a * b;
    v = v - (((((v >> 15) * (v >> 15)) >> 7) * (int32_t)c->H1) >> 4);
    if (v < 0) v = 0;
    if (v > 419430400) v = 419430400;
    return (uint32_t)(v >> 12);
}

/* ---- inverting them: the raw value whose compensated reading is nearest ---- */

static int32_t raw_t(const hxe_bme280_calib *c, double temp_c) {
    int32_t want = (int32_t)(temp_c * 100.0 + (temp_c < 0 ? -0.5 : 0.5));
    int32_t lo = 0, hi = (1 << 20) - 1;
    while (lo < hi) {                                   /* rising with adc_t */
        int32_t mid = lo + (hi - lo) / 2;
        if (hxe_bme280_comp_t(c, mid, NULL) < want) lo = mid + 1; else hi = mid;
    }
    return lo;
}

static int32_t raw_p(const hxe_bme280_calib *c, double pa, int32_t t_fine) {
    uint32_t want = (uint32_t)(pa * 256.0 + 0.5);
    int32_t lo = 0, hi = (1 << 20) - 1;
    while (lo < hi) {                                   /* falling with adc_p */
        int32_t mid = lo + (hi - lo) / 2;
        if (hxe_bme280_comp_p(c, mid, t_fine) > want) lo = mid + 1; else hi = mid;
    }
    if (lo > 0) {
        uint32_t a = hxe_bme280_comp_p(c, lo, t_fine), b = hxe_bme280_comp_p(c, lo - 1, t_fine);
        if (b - want < want - a) lo--;
    }
    return lo;
}

static int32_t raw_h(const hxe_bme280_calib *c, double rh, int32_t t_fine) {
    if (rh < 0) rh = 0;
    if (rh > 100) rh = 100;
    uint32_t want = (uint32_t)(rh * 1024.0 + 0.5);
    int32_t lo = 0, hi = 65535;
    while (lo < hi) {                                   /* rising with adc_h */
        int32_t mid = lo + (hi - lo) / 2;
        if (hxe_bme280_comp_h(c, mid, t_fine) < want) lo = mid + 1; else hi = mid;
    }
    return lo;
}

/* ---- the calibration in the register map ---- */

static void put_calib(hxe_bme280 *b) {
    const hxe_bme280_calib *c = &b->cal;
    uint8_t *r = b->regs;
    uint16_t tp[12] = { c->T1, (uint16_t)c->T2, (uint16_t)c->T3, c->P1, (uint16_t)c->P2, (uint16_t)c->P3,
                        (uint16_t)c->P4, (uint16_t)c->P5, (uint16_t)c->P6, (uint16_t)c->P7, (uint16_t)c->P8,
                        (uint16_t)c->P9 };
    for (int i = 0; i < 12; i++) { r[0x88 + 2 * i] = (uint8_t)tp[i]; r[0x89 + 2 * i] = (uint8_t)(tp[i] >> 8); }
    r[0xA1] = c->H1;
    r[0xE1] = (uint8_t)c->H2; r[0xE2] = (uint8_t)((uint16_t)c->H2 >> 8);
    r[0xE3] = c->H3;
    r[0xE4] = (uint8_t)((uint16_t)c->H4 >> 4);
    r[0xE5] = (uint8_t)((c->H4 & 0x0F) | (((uint16_t)c->H5 & 0x0F) << 4));
    r[0xE6] = (uint8_t)((uint16_t)c->H5 >> 4);
    r[0xE7] = (uint8_t)c->H6;
}

static void reset_regs(hxe_bme280 *b) {
    for (int i = 0xF2; i <= 0xFE; i++) b->regs[i] = 0;
    b->regs[R_ID] = 0x60;
    b->regs[0xF7] = 0x80; b->regs[0xFA] = 0x80; b->regs[0xFD] = 0x80;   /* the skipped-measurement values */
    b->hum_active = 0;
    b->filt_t = b->filt_p = -1;
    b->have_pending = false;
    b->measuring = false;
    hxe_sched_cancel(b->sched, &b->ev);
    put_calib(b);
}

/* ---- measuring ---- */

static const uint8_t os_count[8] = { 0, 1, 2, 4, 8, 16, 16, 16 };

static hxe_time measure_time(const hxe_bme280 *b) {
    unsigned ot = os_count[b->regs[R_CTRL_MEAS] >> 5], op = os_count[(b->regs[R_CTRL_MEAS] >> 2) & 7];
    unsigned oh = os_count[b->hum_active & 7];
    /* typical, in microseconds: 1000 + 2000 * T + (2000 * P + 500) + (2000 * H + 500) */
    hxe_time us = 1000 + 2000u * ot + (op ? 2000u * op + 500 : 0) + (oh ? 2000u * oh + 500 : 0);
    return HXE_US(us);
}

static double env(hxe_env_fn fn, void *ctx, double v, hxe_time t) { return fn ? fn(ctx, t) : v; }

static int32_t filtered(int32_t *state, int32_t v, unsigned coef) {
    if (!coef || *state < 0) { *state = v; return v; }
    *state = (int32_t)(((int64_t)*state * (coef - 1) + v) / coef);
    return *state;
}

static void result(hxe_bme280 *b, hxe_time t) {
    uint8_t meas = b->regs[R_CTRL_MEAS], hum = b->hum_active;
    unsigned st = meas >> 5, sp = (meas >> 2) & 7, sh = hum & 7;
    static const uint8_t coefs[8] = { 0, 2, 4, 8, 16, 16, 16, 16 };
    unsigned coef = coefs[(b->regs[R_CONFIG] >> 2) & 7];
    double tc = env(b->temp_fn, b->temp_ctx, b->temp_c, t);
    int32_t at = raw_t(&b->cal, tc), t_fine;
    hxe_bme280_comp_t(&b->cal, at, &t_fine);
    int32_t ap = raw_p(&b->cal, env(b->press_fn, b->press_ctx, b->press_pa, t), t_fine);
    int32_t ah = raw_h(&b->cal, env(b->hum_fn, b->hum_ctx, b->hum_rh, t), t_fine);
    /* resolution: 16 bits at x1 up to 20 at x16; 20 with the filter on */
    if (st) { at = filtered(&b->filt_t, at, coef); if (!coef && st < 5) at &= ~((1 << (5 - st)) - 1); }
    else at = 0x80000;
    if (sp) { ap = filtered(&b->filt_p, ap, coef); if (!coef && sp < 5) ap &= ~((1 << (5 - sp)) - 1); }
    else ap = 0x80000;
    if (!sh) ah = 0x8000;
    uint8_t d[8] = { (uint8_t)(ap >> 12), (uint8_t)(ap >> 4), (uint8_t)((ap & 15) << 4),
                     (uint8_t)(at >> 12), (uint8_t)(at >> 4), (uint8_t)((at & 15) << 4),
                     (uint8_t)(ah >> 8), (uint8_t)ah };
    if (b->in_burst) { memcpy(b->pending, d, 8); b->have_pending = true; }
    else memcpy(&b->regs[R_DATA], d, 8);
    b->measurements++;
}

static void start_measuring(hxe_bme280 *b, hxe_time now) {
    b->measuring = true;
    hxe_sched_at(b->sched, &b->ev, now + measure_time(b));
}

static void on_event(void *ctx, hxe_time when) {
    hxe_bme280 *b = ctx;
    if (b->measuring) {
        b->measuring = false;
        result(b, when);
        uint8_t mode = b->regs[R_CTRL_MEAS] & 3;
        if (mode == 1 || mode == 2) { b->regs[R_CTRL_MEAS] &= (uint8_t)~3; return; }   /* forced: back to sleep */
        if (mode == 3) {
            static const uint32_t sb_us[8] = { 500, 62500, 125000, 250000, 500000, 1000000, 10000, 20000 };
            hxe_sched_at(b->sched, &b->ev, when + HXE_US(sb_us[b->regs[R_CONFIG] >> 5]));
        }
        return;
    }
    if ((b->regs[R_CTRL_MEAS] & 3) == 3) start_measuring(b, when);              /* normal: the next cycle */
}

/* ---- registers ---- */

static uint8_t reg_read(hxe_bme280 *b, uint8_t r, hxe_time t) {
    if (r == R_STATUS)
        return (uint8_t)((b->measuring ? 0x08 : 0) | (t < b->im_update_until ? 0x01 : 0));
    return b->regs[r];
}

static void reg_write(hxe_bme280 *b, uint8_t r, uint8_t v, hxe_time t) {
    switch (r) {
    case R_RESET:
        if (v == 0xB6) { reset_regs(b); b->im_update_until = t + HXE_MS(2); }
        break;
    case R_CTRL_HUM: b->regs[R_CTRL_HUM] = v & 7; break;          /* used from the next ctrl_meas write */
    case R_CTRL_MEAS: {
        b->regs[R_CTRL_MEAS] = v;
        b->hum_active = b->regs[R_CTRL_HUM];
        uint8_t mode = v & 3;
        if (mode == 0) { hxe_sched_cancel(b->sched, &b->ev); b->measuring = false; }
        else if (!b->measuring && !hxe_event_pending(&b->ev)) start_measuring(b, t);
        else if (mode != 3 && !b->measuring) start_measuring(b, t);      /* forced while in normal's standby */
        break;
    }
    case R_CONFIG: b->regs[R_CONFIG] = v & 0xFD; break;
    default: break;                                     /* read-only */
    }
}

static void end_burst(hxe_bme280 *b) {
    b->in_burst = false;
    if (b->have_pending) { memcpy(&b->regs[R_DATA], b->pending, 8); b->have_pending = false; }
}

/* ---- I2C: a write sets the pointer, then register and value pairs; reads auto-increment ---- */

static bool i2c_start(void *ctx, bool read, hxe_time t) {
    (void)t;
    hxe_bme280 *b = ctx;
    b->in_burst = true;
    if (!read) b->addr_next = true;
    return true;
}
static bool i2c_write(void *ctx, uint8_t v, hxe_time t) {
    hxe_bme280 *b = ctx;
    if (b->addr_next) { b->ptr = v; b->addr_next = false; }
    else { reg_write(b, b->ptr, v, t); b->addr_next = true; }
    return true;
}
static uint8_t i2c_read(void *ctx, bool ack, hxe_time t) {
    (void)ack;
    hxe_bme280 *b = ctx;
    uint8_t v = reg_read(b, b->ptr, t);
    b->ptr++;
    return v;
}
static void i2c_stop(void *ctx, hxe_time t) { (void)t; end_burst(ctx); }

/* ---- SPI: a control byte (bit 7: read, bits 6-0: the register's address
 * without its bit 7), then data; reads auto-increment, writes are pairs ---- */

static int spi_xfer(void *ctx, uint8_t mosi, const hxe_spi_fmt *f, hxe_time t) {
    hxe_bme280 *b = ctx;
    if (f->mode != 0 && f->mode != 3) {
        hxe_log(HXE_WARN, "%s: SPI mode %d; the BME280 takes modes 0 and 3", b->name, f->mode);
        return 0xFF;
    }
    b->in_burst = true;
    int out = 0xFF;
    switch (b->spi_state) {
    case 0:
        b->ptr = (uint8_t)(mosi | 0x80);
        b->spi_state = (mosi & 0x80) ? 1 : 2;
        break;
    case 1:
        out = reg_read(b, b->ptr, t);
        b->ptr++;
        break;
    default:
        reg_write(b, b->ptr, mosi, t);
        b->spi_state = 0;
        break;
    }
    return out;
}

static void on_cs(void *ctx, hxe_net *n, hxe_level lvl, hxe_time t) {
    (void)n; (void)t;
    hxe_bme280 *b = ctx;
    if (lvl != HXE_LVL_0) { b->spi_state = 0; end_burst(b); }
}

void hxe_bme280_set_calib(hxe_bme280 *b, const hxe_bme280_calib *c) {
    b->cal = *c;
    put_calib(b);
}

void hxe_bme280_init(hxe_bme280 *b, const char *name, hxe_sched *s, uint8_t addr7) {
    memset(b, 0, sizeof *b);
    b->name = name;
    b->sched = s;
    b->cal = hxe_bme280_typical;
    b->temp_c = 25.0;
    b->press_pa = 101325.0;
    b->hum_rh = 40.0;
    hxe_event_init(&b->ev, on_event, b);
    reset_regs(b);
    b->i2c = (hxe_i2c_dev){ .addr = addr7, .name = name, .start = i2c_start, .write = i2c_write,
                            .read = i2c_read, .stop = i2c_stop, .ctx = b };
    b->spi = (hxe_spi_dev){ .xfer = spi_xfer, .ctx = b, .name = name };
}

void hxe_bme280_spi_cs(hxe_bme280 *b, hxe_net *cs) {
    b->spi.cs = cs;
    hxe_net_listen(cs, &b->cs_lis, on_cs, b);
}
