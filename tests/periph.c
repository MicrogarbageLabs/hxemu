/* tests/periph.c -- the ATmega328P's external and pin-change interrupts, ADC,
 * SPI and TWI, running the test firmware (fw/exint.c, adc.c, spi.c, twi.c)
 * against devices on its pins and buses. hxci tests. */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "periph"
#include "hxtests.h"
#include "core/hxe_load.h"
#include "core/hxe_log.h"
#include "mcu/hxe_m328p.h"
#include "fw_images.h"

#include <stdio.h>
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

#define CYCLES(n) ((hxe_time)(n) * HXE_NS(62) + (hxe_time)(n) * HXE_PS(500))   /* n cycles at 16 MHz */

typedef struct { hxe_net_listener l; int n; hxe_time t[256]; int lvl[256]; } pinrec;
static void on_pin(void *ctx, hxe_net *net, hxe_level lvl, hxe_time t) {
    (void)net;
    pinrec *r = ctx;
    if (r->n < 256) { r->t[r->n] = t; r->lvl[r->n] = lvl == HXE_LVL_1; r->n++; }
}
static void watch(pinrec *r, const char *pin) {
    memset(r, 0, sizeof *r);
    hxe_net *n = hxe_m328p_pin(m, pin);
    HXREQUIRE(n != NULL);
    hxe_net_listen(n, &r->l, on_pin, r);
}

typedef struct { hxe_uart_end end; int n; char s[256]; } uartrec;
static void on_uart(void *ctx, const hxe_uart_frame *f, hxe_time t) {
    (void)t;
    uartrec *u = ctx;
    if (u->n < 255) { u->s[u->n++] = (char)f->data; u->s[u->n] = 0; }
}
static void attach(uartrec *u) {
    memset(u, 0, sizeof *u);
    u->end.rx = on_uart;
    u->end.ctx = u;
    hxe_uart_connect(&u->end, &m->usart0.end);
}

/* a test's own driver on a pin: a button, a signal generator */
static hxe_net_drv *driver(const char *pin) {
    static hxe_net_drv drv[8];
    static int n;
    if (n == 8) n = 0;
    hxe_net_attach(hxe_m328p_pin(m, pin), &drv[n]);
    return &drv[n++];
}

static char logged[2048];
static void capture(void *ctx, hxe_log_level lvl, const char *msg) {
    (void)ctx; (void)lvl;
    strncat(logged, msg, sizeof logged - strlen(logged) - 2);
    strcat(logged, "\n");
}

/* ---- external and pin-change interrupts ---- */

HXTEST(int0_falling_int1_level_pcint_any_change) {
    boot(fw_exint_hex);
    pinrec led; watch(&led, "PB5");
    hxe_net_drv *int0 = driver("PD2"), *int1 = driver("PD3"), *pc0 = driver("PB0");
    run_to(HXE_MS(1));
    int before = led.n;
    hxe_net_drive(int0, HXE_DRIVE_0);                /* a button press */
    run_to(HXE_MS(2));
    HXREQUIRE_EQ_INT(led.n, before + 1);
    /* asleep: wake (4 cycles), interrupt entry (4), the vector's JMP and the handler's prologue */
    hxe_time latency = led.t[before] - HXE_MS(1);
    if (latency > CYCLES(40)) hxtests_note("INT0 latency %.3f us", hxe_seconds(latency) * 1e6);
    HXCHECK(latency >= CYCLES(8) && latency <= CYCLES(40));
    hxe_net_drive(int0, HXE_DRIVE_Z);                /* released: rising, which INT0 ignores */
    run_to(HXE_MS(3));
    hxe_net_drive(int0, HXE_DRIVE_0);
    run_to(HXE_MS(4));
    HXCHECK_EQ_INT(m->store[0x3E], 2);               /* GPIOR0 */

    hxe_net_drive(pc0, HXE_DRIVE_0);                 /* PCINT0 on both edges */
    run_to(HXE_MS(5));
    hxe_net_drive(pc0, HXE_DRIVE_Z);
    run_to(HXE_MS(6));
    HXCHECK_EQ_INT(m->store[0x4A], 2);               /* GPIOR1 */

    hxe_net_drive(int1, HXE_DRIVE_0);                /* low level: fires until the handler turns it off */
    run_to(HXE_MS(7));
    HXCHECK_EQ_INT(m->store[0x4B], 5);               /* GPIOR2 */
    HXCHECK_EQ_INT(m->exint.eimsk, 1);
    HXCHECK_EQ_INT(m->store[0x3E], 2);               /* INT0 untouched */
}

/* ---- ADC ---- */

HXTEST(adc_conversions_free_running_and_timer_trigger) {
    boot(fw_adc_hex);
    hxe_avr_adc_set_volts(&m->adc, 0, 2.5);
    uartrec u; attach(&u);
    pinrec busy; watch(&busy, "PB5");
    pinrec fr; watch(&fr, "PB4");
    pinrec t1; watch(&t1, "PB3");
    HXREQUIRE(run_to_break(HXE_MS(50)));
    /* 2.5 V of 5: 512; A1 pulled up: AVcc, 1023; 1.1 V of 5: 225; 314 mV of 1.1 V: 292; 512 << 6 >> 8: 128 */
    HXCHECK_EQ_STR(u.s, "A0=512 A1=1023 BG=225 T=292 L=128 F=5 T1=5 \n");

    /* the first conversion: 25 ADC clocks of 128 cycles (200 us), from the next ADC clock edge */
    HXREQUIRE(busy.n >= 3);
    hxe_time first = busy.t[2] - busy.t[1];
    if (first < HXE_US(200) || first > HXE_US(210)) hxtests_note("first conversion %.3f us", hxe_seconds(first) * 1e6);
    HXCHECK(first >= HXE_US(200) && first <= HXE_US(210));

    /* free running: 13 ADC clocks (104 us) apart; the interrupt's latency varies by the instruction it waits for */
    HXREQUIRE(fr.n >= 6);
    for (int i = 2; i <= 5; i++) {
        hxe_time d = fr.t[i] - fr.t[i - 1];
        HXCHECK(d >= HXE_US(104) - CYCLES(4) && d <= HXE_US(104) + CYCLES(4));
    }
    /* Timer1 compare B every 3200 cycles (200 us) */
    HXREQUIRE(t1.n >= 6);
    for (int i = 2; i <= 5; i++) {
        hxe_time d = t1.t[i] - t1.t[i - 1];
        HXCHECK(d >= HXE_US(200) - CYCLES(4) && d <= HXE_US(200) + CYCLES(4));
    }
}

/* a trigger that comes while a conversion runs is ignored: at fosc/128 an
 * auto-triggered conversion takes 13.5 * 128 cycles (108 us), so triggers
 * 100 us apart give a conversion every 200 us */
HXTEST(adc_trigger_during_a_conversion_is_ignored) {
    boot(fw_adc_hex);
    run_to(HXE_US(10));
    hxe_avr_adc *a = &m->adc;
    a->adcsra = 0x80 | 0x20 | 7;                     /* ADEN, ADATE, /128 */
    a->adcsrb = 5;
    a->first = false;
    int done = 0;
    hxe_time last = 0, gap = 0;
    for (int k = 1; k <= 8; k++) {
        hxe_avr_adc_trigger(a, 5, sched.now);
        hxe_time t = sched.now;
        hxe_sched_run(&sched, NULL, t + HXE_US(100));
        if (a->adcsra & 0x10) {                      /* ADIF */
            a->adcsra &= (uint8_t)~0x10;
            if (done++) gap = t - last;
            last = t;
        }
    }
    HXCHECK_EQ_INT(done, 4);
    HXCHECK_EQ_UINT(gap, HXE_US(200));
}

static double ramp(void *ctx, hxe_time t) { (void)ctx; return hxe_seconds(t) * 1000.0; }   /* 1 V per ms */

HXTEST(adc_source_function_and_debug_view) {
    boot(fw_adc_hex);
    hxe_avr_adc_set_source(&m->adc, 0, ramp, NULL);
    HXCHECK(hxe_avr_adc_volts(&m->adc, 0, HXE_MS(2)) > 1.99);
    HXCHECK(hxe_avr_adc_volts(&m->adc, 14, 0) == 1.1);
    uartrec u; attach(&u);
    HXREQUIRE(run_to_break(HXE_MS(50)));
    /* A0 is sampled 13.5 ADC clocks into the first conversion, some 0.1 ms in: about 0.1 V, near 20 */
    unsigned a0 = 0;
    HXREQUIRE(sscanf(u.s, "A0=%u", &a0) == 1);
    HXCHECK(a0 > 10 && a0 < 40);
}

/* ---- SPI ---- */

typedef struct {
    hxe_spi_dev dev;
    hxe_net_listener cs_lis;
    uint8_t ready, next[3];
    int idx, n;
    bool off;
    hxe_time t[16];
    hxe_spi_fmt f;
} flashdev;

static int flash_xfer(void *ctx, uint8_t mosi, const hxe_spi_fmt *f, hxe_time t) {
    flashdev *d = ctx;
    if (d->off) return -1;
    uint8_t out = d->ready;
    if (d->n < 16) d->t[d->n++] = t;
    d->f = *f;
    if (d->idx < 0 && mosi == 0x9F) d->idx = 0;
    if (d->idx >= 0 && d->idx < 3) d->ready = d->next[d->idx++];
    else d->ready = 0xFF;
    return out;
}
static void flash_cs(void *ctx, hxe_net *n, hxe_level lvl, hxe_time t) {
    (void)n; (void)t;
    flashdev *d = ctx;
    if (lvl != HXE_LVL_0) { d->idx = -1; d->ready = 0xFF; }      /* deselected: the command ends */
}

HXTEST(spi_master_wcol_and_slave) {
    boot(fw_spi_hex);
    uartrec u; attach(&u);
    static flashdev fd;
    fd = (flashdev){ .ready = 0xFF, .next = { 0xEF, 0x40, 0x18 }, .idx = -1 };
    fd.dev = (hxe_spi_dev){ .cs = hxe_m328p_pin(m, "PB2"), .xfer = flash_xfer, .ctx = &fd, .name = "flash" };
    hxe_spi_attach(&m->spi.bus, &fd.dev);
    hxe_net_listen(hxe_m328p_pin(m, "PB2"), &fd.cs_lis, flash_cs, &fd);
    hxe_net_drv *ss = driver("PB2");

    while (m->store[0x3E] != 1 && sched.now < HXE_MS(20)) run_to(sched.now + HXE_US(10));
    HXREQUIRE_EQ_INT(m->store[0x3E], 1);
    /* fosc/4, mode 0, MSB first: 8 clocks of 4 cycles, 2 us a byte */
    HXREQUIRE(fd.n >= 4);
    HXCHECK_EQ_UINT(fd.f.sck_period, CYCLES(4));
    HXCHECK_EQ_INT(fd.f.mode, 0);
    HXCHECK(!fd.f.lsb_first);
    for (int i = 1; i < 4; i++) {
        hxe_time d = fd.t[i] - fd.t[i - 1];
        HXCHECK(d >= HXE_US(2) && d <= HXE_US(4));
    }

    /* now a slave: a master on the bus selects it and sends 0xA5, and gets the 0x5A firmware left in SPDR */
    fd.off = true;
    hxe_net_drive(ss, HXE_DRIVE_0);
    hxe_spi_fmt f = { .mode = 0, .sck_period = HXE_US(1) };
    HXCHECK_EQ_INT(hxe_spi_xfer(&m->spi.bus, NULL, 0xA5, &f, sched.now), 0x5A);
    hxe_net_drive(ss, HXE_DRIVE_Z);
    HXREQUIRE(run_to_break(sched.now + HXE_MS(5)));
    HXCHECK_EQ_STR(u.s, "ID EF4018 WCOL 10 S A5\n");
}

/* ---- TWI ---- */

typedef struct {
    hxe_i2c_dev dev;
    uint8_t regs[256], ptr;
    bool first;
    int nw;
    hxe_time tw[16];
} regdev;

static bool rd_start(void *ctx, bool read, hxe_time t) { (void)t; regdev *d = ctx; if (!read) d->first = true; return true; }
static bool rd_write(void *ctx, uint8_t b, hxe_time t) {
    regdev *d = ctx;
    if (d->nw < 16) d->tw[d->nw++] = t;
    if (d->first) { d->ptr = b; d->first = false; } else d->regs[d->ptr++] = b;
    return true;
}
static uint8_t rd_read(void *ctx, bool ack, hxe_time t) { (void)ack; (void)t; regdev *d = ctx; return d->regs[d->ptr++]; }

static regdev *add_regdev(void) {
    static regdev rd;
    memset(&rd, 0, sizeof rd);
    rd.regs[0xD0] = 0x60;
    rd.dev = (hxe_i2c_dev){ .addr = 0x76, .name = "regs", .start = rd_start, .write = rd_write, .read = rd_read, .ctx = &rd };
    hxe_i2c_attach(&m->twi.bus, &rd.dev);
    return &rd;
}

HXTEST(twi_register_reads_writes_and_nack) {
    boot(fw_twi_hex);
    uartrec u; attach(&u);
    regdev *rd = add_regdev();
    logged[0] = 0;
    hxe_log_set(capture, NULL);
    HXREQUIRE(run_to_break(HXE_MS(50)));
    hxe_log_set(NULL, NULL);
    HXCHECK_EQ_STR(u.s, "ID 60 RD 27A0 NACK 20\n");
    HXCHECK_EQ_INT(rd->regs[0xF4], 0x27);
    HXCHECK_EQ_INT(rd->regs[0xF5], 0xA0);
    HXCHECK(strstr(logged, "pull-ups") == NULL);     /* the firmware turned on the internal ones */
    /* 100 kHz: a byte and its ACK are 9 SCL periods of 160 cycles, 90 us */
    HXCHECK_EQ_UINT(hxe_avr_twi_scl_period(&m->twi), HXE_US(10));
    hxe_time d = rd->tw[3] - rd->tw[2];               /* 0x27, then 0xA0 */
    HXCHECK(d >= HXE_US(90) && d <= HXE_US(92));
}

HXTEST(twi_with_nobody_on_the_bus_runs_to_the_end) {
    boot(fw_twi_hex);
    uartrec u; attach(&u);
    HXREQUIRE(run_to_break(HXE_MS(50)));
    /* every address NACKed (0x20, 0x48), data bytes after SLA+W too (0x30) */
    HXCHECK(strstr(u.s, "!20") != NULL);
    HXCHECK(strstr(u.s, "!30") != NULL);
    HXCHECK(strstr(u.s, "!48") != NULL);
    HXCHECK(strstr(u.s, "NACK 20\n") != NULL);
}

HXTEST(twi_without_pullups_is_reported) {
    boot(fw_twi_hex);
    add_regdev();
    hxe_net_drv *scl = driver("PC5");
    hxe_net_drive(scl, HXE_DRIVE_0);                 /* held low: what no pull-up looks like to a master */
    logged[0] = 0;
    hxe_log_set(capture, NULL);
    run_to_break(HXE_MS(50));
    hxe_log_set(NULL, NULL);
    HXCHECK(strstr(logged, "pull-ups") != NULL);
}

/* ---- watchdog and EEPROM ---- */

HXTEST(watchdog_reset_wdrf_interrupt_mode_and_feeding) {
    boot(fw_wdt_hex);
    uartrec u; attach(&u);
    pinrec led; watch(&led, "PB5");
    HXREQUIRE(run_to_break(HXE_S(1)));
    /* power-on, then a watchdog reset; WDE held by WDRF (0x08) until WDRF is cleared */
    HXCHECK_EQ_STR(u.s, "R01 R09 08 00 I3 W\n");
    HXCHECK_EQ_UINT(m->wdt.resets, 1);
    /* interrupt mode: 2048 cycles of the 128 kHz oscillator, 16 ms */
    HXREQUIRE(led.n >= 3);
    for (int i = led.n - 2; i < led.n; i++) {
        hxe_time d = led.t[i] - led.t[i - 1];
        HXCHECK(d >= HXE_MS(16) - CYCLES(4) && d <= HXE_MS(16) + CYCLES(4));
    }
}

HXTEST(eeprom_write_timing_modes_ready_and_persistence) {
    boot(fw_eeprom_hex);
    uartrec u; attach(&u);
    pinrec busy; watch(&busy, "PB5");
    HXREQUIRE(run_to_break(HXE_S(1)));
    HXCHECK_EQ_STR(u.s, "C FF E FF 00 R1\n");  /* erased reads 0xFF; write-only 0x0F then 0xF0 leaves 0 */
    HXCHECK_EQ_INT(m->eeprom[0], 0x00);
    HXCHECK_EQ_INT(m->eeprom[4], 0x00);
    HXCHECK(m->ee.dirty);
    /* an erase and write takes 3.4 ms */
    HXREQUIRE(busy.n >= 3);
    hxe_time d = busy.t[2] - busy.t[1];
    HXCHECK(d >= HXE_US(3400) && d <= HXE_US(3400) + CYCLES(20));

    /* the reset button: the EEPROM keeps its contents, MCUSR says why */
    hxe_m328p_reset(m, HXE_M328P_EXTRF);
    HXCHECK_EQ_INT(m->mcusr, HXE_M328P_PORF | HXE_M328P_EXTRF);
    HXREQUIRE(run_to_break(sched.now + HXE_S(1)));
    HXCHECK_EQ_STR(u.s, "C FF E FF 00 R1\nC 00 E FF 00 R1\n");
    HXCHECK_EQ_INT(m->eeprom[0], 0x01);
}

HXTESTS_MAIN()
