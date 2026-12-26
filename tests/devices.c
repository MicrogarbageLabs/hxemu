/* tests/devices.c -- the board's parts: a BME280 read by firmware over TWI
 * (its readings checked with the datasheet's floating-point compensation, a
 * different formula from the one the model inverts) and driven directly over
 * SPI; a bouncing button, LEDs lit, dim and PWM-dimmed; a buzzer playing two
 * notes. hxci tests. */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "devices"
#include "hxtests.h"
#include "core/hxe_load.h"
#include "core/hxe_log.h"
#include "dev/hxe_bme280.h"
#include "dev/hxe_button.h"
#include "dev/hxe_buzzer.h"
#include "dev/hxe_led.h"
#include "mcu/hxe_m328p.h"
#include "fw_images.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static hxe_sched sched;
static hxe_m328p *m;
static hxe_runner runner;

static void boot(const char *hex) {
    if (m) { hxe_m328p_destroy(m); hxe_sched_free(&sched); }
    hxe_sched_init(&sched);
    m = hxe_m328p_create(&sched, 16000000);
    char err[200] = "";
    long n = hxe_load_ihex(hex, strlen(hex), m->flash, sizeof m->flash, err, sizeof err);
    if (n <= 0) hxtests_note("load: %s", err);
    HXREQUIRE(n > 0);
    runner = hxe_avr_runner(&m->cpu);
}

static void run_to(hxe_time t) { hxe_sched_run(&sched, &runner, t); }

static bool run_to_break(hxe_time limit) {
    while (sched.now < limit && m->cpu.state != HXE_AVR_STOPPED) hxe_sched_run(&sched, &runner, limit);
    return m->cpu.stop == HXE_AVR_STOP_BREAK;
}

typedef struct { hxe_uart_end end; int n; char s[1024]; } uartrec;
static void on_uart(void *ctx, const hxe_uart_frame *f, hxe_time t) {
    (void)t;
    uartrec *u = ctx;
    if (u->n < 1023) { u->s[u->n++] = (char)f->data; u->s[u->n] = 0; }
}
static void attach(uartrec *u) {
    memset(u, 0, sizeof *u);
    u->end.rx = on_uart;
    u->end.ctx = u;
    hxe_uart_connect(&u->end, &m->usart0.end);
}

/* ---- the datasheet's floating-point compensation (section 8.1) ---- */

typedef struct { double T1, T2, T3, P1, P2, P3, P4, P5, P6, P7, P8, P9, H1, H2, H3, H4, H5, H6; } fcal;

static double comp(const fcal *c, int32_t adc_t, int32_t adc_p, int32_t adc_h, double *press, double *hum) {
    double v1 = (adc_t / 16384.0 - c->T1 / 1024.0) * c->T2;
    double v2 = (adc_t / 131072.0 - c->T1 / 8192.0) * (adc_t / 131072.0 - c->T1 / 8192.0) * c->T3;
    double t_fine = (double)(int32_t)(v1 + v2), temp = (v1 + v2) / 5120.0;
    v1 = t_fine / 2.0 - 64000.0;
    v2 = v1 * v1 * c->P6 / 32768.0;
    v2 = v2 + v1 * c->P5 * 2.0;
    v2 = v2 / 4.0 + c->P4 * 65536.0;
    v1 = (c->P3 * v1 * v1 / 524288.0 + c->P2 * v1) / 524288.0;
    v1 = (1.0 + v1 / 32768.0) * c->P1;
    double p = 1048576.0 - adc_p;
    p = (p - v2 / 4096.0) * 6250.0 / v1;
    v1 = c->P9 * p * p / 2147483648.0;
    v2 = p * c->P8 / 32768.0;
    *press = p + (v1 + v2 + c->P7) / 16.0;
    double h = t_fine - 76800.0;
    h = (adc_h - (c->H4 * 64.0 + c->H5 / 16384.0 * h)) *
        (c->H2 / 65536.0 * (1.0 + c->H6 / 67108864.0 * h * (1.0 + c->H3 / 67108864.0 * h)));
    h = h * (1.0 - c->H1 * h / 524288.0);
    *hum = h < 0 ? 0 : h > 100 ? 100 : h;
    return temp;
}

static int hexbytes(const char *s, uint8_t *out, int n) {
    for (int i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(s + 2 * i, "%2x", &v) != 1) return 0;
        out[i] = (uint8_t)v;
    }
    return 1;
}

static fcal parse_calib(const uint8_t *c1, const uint8_t *c2) {
#define U16(i) ((double)(uint16_t)(c1[i] | c1[(i) + 1] << 8))
#define S16(i) ((double)(int16_t)(c1[i] | c1[(i) + 1] << 8))
    fcal c = { U16(0), S16(2), S16(4), U16(6), S16(8), S16(10), S16(12), S16(14), S16(16), S16(18), S16(20), S16(22),
               c1[25], (double)(int16_t)(c2[0] | c2[1] << 8), c2[2],
               (double)(int16_t)((int16_t)(int8_t)c2[3] * 16 | (c2[4] & 0x0F)),
               (double)(int16_t)((int16_t)(int8_t)c2[5] * 16 | (c2[4] >> 4)), (double)(int8_t)c2[6] };
#undef U16
#undef S16
    return c;
}

HXTEST(bme280_read_by_firmware_over_twi) {
    boot(fw_bme280_hex);
    uartrec u; attach(&u);
    static hxe_bme280 bme;
    hxe_bme280_init(&bme, "bme280", &sched, 0x76);
    bme.temp_c = 23.45;
    bme.press_pa = 98765.4;
    bme.hum_rh = 52.3;
    hxe_i2c_attach(&m->twi.bus, &bme.i2c);
    HXREQUIRE(run_to_break(HXE_S(1)));
    const char *id = strstr(u.s, "ID "), *c1s = strstr(u.s, "\nC1 "), *c2s = strstr(u.s, "\nC2 "), *ds = strstr(u.s, "\nD "),
               *ps = strstr(u.s, "\nP ");
    HXREQUIRE(id && c1s && c2s && ds && ps);
    HXCHECK(!strncmp(id, "ID 60", 5));
    uint8_t c1[26], c2[7], d[8];
    HXREQUIRE(hexbytes(c1s + 4, c1, 26) && hexbytes(c2s + 4, c2, 7) && hexbytes(ds + 3, d, 8));
    fcal c = parse_calib(c1, c2);
    int32_t ap = d[0] << 12 | d[1] << 4 | d[2] >> 4, at = d[3] << 12 | d[4] << 4 | d[5] >> 4, ah = d[6] << 8 | d[7];
    double p, h, t = comp(&c, at, ap, ah, &p, &h);
    hxtests_note("read %.3f C, %.2f Pa, %.3f %%RH", t, p, h);
    /* x1 oversampling: 16-bit temperature and pressure (0.08 C, 2.6 Pa a step) */
    HXCHECK(fabs(t - 23.45) < 0.1);
    HXCHECK(fabs(p - 98765.4) < 4.0);
    HXCHECK(fabs(h - 52.3) < 0.1);
    /* forced x1/x1/x1 takes 8 ms typical; the firmware polled status meanwhile */
    HXCHECK(atoi(ps + 3) > 5);
    HXCHECK_EQ_UINT(bme.measurements, 1);
    HXCHECK_EQ_INT(bme.regs[0xF4] & 3, 0);            /* back to sleep */
}

/* ---- the BME280 over SPI, host-side ---- */

static hxe_spi_bus bus;
static hxe_net cs;
static hxe_net_drv cs_drv;
static const hxe_spi_fmt fmt0 = { .mode = 0, .sck_period = HXE_US(1) };

static void select_(bool on) { hxe_net_drive(&cs_drv, on ? HXE_DRIVE_0 : HXE_DRIVE_1); }
static uint8_t x(uint8_t v) { return hxe_spi_xfer(&bus, NULL, v, &fmt0, hxe_sched_now(&sched)); }
static void spi_write(uint8_t reg, uint8_t v) { select_(true); x(reg & 0x7F); x(v); select_(false); }

static double spi_temp(hxe_bme280 *b, int burst_split_ms, double change_to) {
    uint8_t d[8];
    select_(true);
    x(0xF7);
    for (int i = 0; i < 3; i++) d[i] = x(0);
    if (burst_split_ms) {                                /* measurements finish mid-burst */
        b->temp_c = change_to;
        hxe_sched_run(&sched, NULL, sched.now + HXE_MS(burst_split_ms));
    }
    for (int i = 3; i < 8; i++) d[i] = x(0);
    select_(false);
    int32_t at = d[3] << 12 | d[4] << 4 | d[5] >> 4;
    return hxe_bme280_comp_t(&b->cal, at, NULL) / 100.0;
}

HXTEST(bme280_over_spi_normal_mode_burst_lock_and_filter) {
    if (m) { hxe_m328p_destroy(m); m = NULL; hxe_sched_free(&sched); }
    hxe_sched_init(&sched);
    memset(&bus, 0, sizeof bus);
    hxe_net_init(&cs, "CSB", &sched);
    hxe_net_attach(&cs, &cs_drv);
    select_(false);
    static hxe_bme280 b;
    hxe_bme280_init(&b, "bme280", &sched, 0x76);
    hxe_bme280_spi_cs(&b, &cs);
    hxe_spi_attach(&bus, &b.spi);

    select_(true); x(0xD0); uint8_t id = x(0); select_(false);
    HXCHECK_EQ_INT(id, 0x60);
    spi_write(0xF5, 0x00);                               /* t_sb 0.5 ms, no filter */
    spi_write(0xF4, 0x27);                               /* T x1, P x1, normal */
    hxe_sched_run(&sched, NULL, HXE_S(1));
    /* a cycle is 5.5 ms measuring (1 + 2 + 2.5) and 0.5 ms standby: 166 in a second */
    HXCHECK(b.measurements >= 165 && b.measurements <= 167);
    HXCHECK(fabs(spi_temp(&b, 0, 0) - 25.0) < 0.1);

    /* a burst read is consistent: what finishes during it waits for CS to rise */
    HXCHECK(fabs(spi_temp(&b, 20, 30.0) - 25.0) < 0.1);
    HXCHECK(fabs(spi_temp(&b, 0, 0) - 30.0) < 0.1);

    /* IIR filter, coefficient 16: a step from 30 to 40 moves by 1/16 a measurement */
    spi_write(0xF5, 4 << 2);
    b.temp_c = 40.0;
    hxe_sched_run(&sched, NULL, sched.now + HXE_MS(7));  /* the next result (one with the filter's seed) */
    hxe_sched_run(&sched, NULL, sched.now + HXE_MS(6));  /* and one filtered step */
    double t = spi_temp(&b, 0, 0);
    hxtests_note("filtered: %.3f C", t);
    HXCHECK(t > 30.0 && t < 33.0);
}

/* ---- buttons and LEDs ---- */

HXTEST(bouncing_button_debounced_leds_on_dim_and_pwm) {
    boot(fw_button_hex);
    uartrec u; attach(&u);
    static hxe_button btn;
    static hxe_led led, dim, pwm;
    hxe_button_init(&btn, "button", hxe_m328p_pin(m, "D2"), &sched, false, HXE_MS(1));
    hxe_led_init(&led, "L", hxe_m328p_pin(m, "D13"), false);
    hxe_led_init(&dim, "dim", hxe_m328p_pin(m, "D12"), false);
    hxe_led_init(&pwm, "pwm", hxe_m328p_pin(m, "D6"), false);
    run_to(HXE_MS(10));
    HXCHECK_EQ_INT(hxe_led_get(&dim), HXE_LED_DIM);      /* lit through the pull-up only */
    hxe_led_take(&pwm, sched.now);
    run_to(HXE_MS(20));
    double duty = hxe_led_take(&pwm, sched.now);
    HXCHECK(duty > 0.249 && duty < 0.251);               /* fast PWM, 64 of 256 ticks */
    for (int i = 0; i < 3; i++) {
        hxe_button_set(&btn, true);
        run_to(sched.now + HXE_MS(50));
        hxe_button_set(&btn, false);
        run_to(sched.now + HXE_MS(50));
    }
    HXREQUIRE(run_to_break(sched.now + HXE_MS(100)));
    unsigned p = 0, r = 0;
    HXREQUIRE(sscanf(u.s, "P %u R %u", &p, &r) == 2);
    HXCHECK_EQ_INT(p, 3);
    hxtests_note("raw falling edges: %u", r);
    HXCHECK(r > 3);                                      /* the bounces */
    HXCHECK_EQ_INT(hxe_led_get(&led), HXE_LED_ON);       /* toggled three times */
    HXCHECK(btn.edges > 6);
}

/* ---- a buzzer ---- */

static float audio[48000];
static int naudio;
static void collect(void *ctx, const float *s, int n, int ch, uint32_t rate, hxe_time t0) {
    (void)ctx; (void)ch; (void)rate; (void)t0;
    for (int i = 0; i < n && naudio < 48000; i++) audio[naudio++] = s[i];
}

HXTEST(buzzer_two_notes_pitch_and_sound) {
    boot(fw_tone_hex);
    static hxe_buzzer bz;
    hxe_buzzer_init(&bz, "buzzer", hxe_m328p_pin(m, "D9"), &sched);
    naudio = 0;
    hxe_buzzer_stream(&bz, (hxe_audio_sink){ collect, NULL }, 48000, 480);
    run_to(HXE_MS(100));
    double f1 = hxe_buzzer_freq(&bz, sched.now);
    run_to(HXE_MS(300));
    double f2 = hxe_buzzer_freq(&bz, sched.now);
    HXREQUIRE(run_to_break(HXE_S(1)));
    hxe_buzzer_flush(&bz, sched.now);
    double f3 = hxe_buzzer_freq(&bz, sched.now);
    hxtests_note("%.3f Hz, %.3f Hz, then %.1f", f1, f2, f3);
    HXCHECK(fabs(f1 - 16e6 / (16.0 * 2272)) < 0.01);
    HXCHECK(fabs(f2 - 16e6 / (16.0 * 1136)) < 0.01);
    HXCHECK(f3 == 0.0);
    /* the sound: zero crossings at twice the pitch, then silence */
    HXREQUIRE(naudio > 48000 * 45 / 100);
    int crossings = 0;
    for (int i = 48000 / 100 + 1; i < 48000 * 19 / 100; i++) crossings += (audio[i - 1] < 0) != (audio[i] < 0);
    hxtests_note("%d crossings in 180 ms", crossings);
    HXCHECK(crossings >= 156 && crossings <= 161);
    HXCHECK(fabsf(audio[naudio - 1]) < 0.01f);
}

HXTESTS_MAIN()
