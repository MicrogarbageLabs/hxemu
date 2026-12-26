/* tests/m328p.c -- the ATmega328P running real firmware (fw/NAME.c, built by
 * fw/build.sh into tests/fw_images.h): pin edges and UART frames checked
 * against the times the datasheet gives, interrupts, sleep, PWM, and the
 * loaders. hxci tests. */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "m328p"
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

/* run until the firmware returns from main (its BREAK), or the limit */
static bool run_to_break(hxe_time limit) {
    while (sched.now < limit && m->cpu.state != HXE_AVR_STOPPED) hxe_sched_run(&sched, &runner, limit);
    return m->cpu.stop == HXE_AVR_STOP_BREAK;
}

/* ---- recorders ---- */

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

typedef struct { hxe_uart_end end; int n; char s[256]; hxe_time t[256]; hxe_uart_frame f[256]; } uartrec;
static void on_uart(void *ctx, const hxe_uart_frame *f, hxe_time t) {
    uartrec *u = ctx;
    if (u->n < 255) { u->s[u->n] = (char)f->data; u->t[u->n] = t; u->f[u->n] = *f; u->n++; u->s[u->n] = 0; }
}
static void attach(uartrec *u) {
    memset(u, 0, sizeof *u);
    u->end.rx = on_uart;
    u->end.ctx = u;
    hxe_uart_connect(&u->end, &m->usart0.end);
}

#define CYCLES(n) ((hxe_time)(n) * HXE_NS(62) + (hxe_time)(n) * HXE_PS(500))   /* n cycles at 16 MHz */

/* ---- tests ---- */

HXTEST(blink_timing) {
    boot(fw_blink_hex);
    pinrec led; watch(&led, "D13");
    HXREQUIRE(run_to_break(HXE_S(2)));
    HXREQUIRE_EQ_INT(led.n, 5);                 /* configured as an output (low), then four toggles */
    HXCHECK_EQ_INT(led.lvl[0], 0);
    HXCHECK_EQ_INT(led.lvl[1], 1);
    HXCHECK_EQ_INT(led.lvl[4], 0);
    /* 250 overflows of 256 ticks of 64 cycles: 256 ms; the polling loop adds a few cycles, the same each time */
    hxe_time interval = HXE_MS(256);
    HXCHECK(led.t[1] >= interval && led.t[1] < interval + HXE_US(20));
    for (int i = 2; i <= 4; i++) {
        hxe_time d = led.t[i] - led.t[i - 1];
        if (d < interval - HXE_US(2) || d > interval + HXE_US(2))
            hxtests_note("toggle %d after %.6f s", i, hxe_seconds(d));
        HXCHECK(d >= interval - HXE_US(2) && d <= interval + HXE_US(2));
    }
}

HXTEST(uart_frames_at_two_speeds) {
    boot(fw_hello_hex);
    uartrec u; attach(&u);
    HXREQUIRE(run_to_break(HXE_S(1)));
    HXCHECK_EQ_STR(u.s, "hello, hxemu\n9600\n");
    /* 115200 with U2X0 and UBRR0 = 16: a bit is 17 * 8 cycles, a frame 10 bits, back to back */
    HXCHECK_EQ_UINT(u.f[0].bit_time, CYCLES(136));
    HXCHECK_EQ_UINT(u.t[1] - u.t[0], CYCLES(1360));
    HXCHECK_EQ_UINT(u.t[12] - u.t[11], CYCLES(1360));
    HXCHECK_EQ_INT(u.f[0].bits, 8);
    HXCHECK_EQ_INT(u.f[0].stop, 1);
    /* 9600 with UBRR0 = 103: a bit is 104 * 16 cycles */
    HXCHECK_EQ_UINT(u.f[13].bit_time, CYCLES(1664));
    HXCHECK_EQ_UINT(u.t[14] - u.t[13], CYCLES(16640));
}

HXTEST(tick_interrupts_sleep_and_echo) {
    boot(fw_tick_hex);
    pinrec done; watch(&done, "PB0");
    uartrec u; attach(&u);
    run_to(HXE_MS(12));
    HXREQUIRE_EQ_INT(done.n, 2);                /* output low, then high after 10 ticks */
    /* ticks every 16000 cycles (1 ms) from the timer's start, a few microseconds after reset */
    HXCHECK(done.t[1] >= HXE_MS(10) && done.t[1] < HXE_MS(10) + HXE_US(50));
    /* asleep between ticks: far fewer instructions than cycles */
    HXCHECK(m->cpu.instructions * 20 < m->cpu.cycles);

    /* a byte at the USART's speed is echoed; one at another speed arrives with FE and garbled */
    hxe_uart_frame f = { .data = 'a', .bit_time = CYCLES(1664), .bits = 8, .stop = 1 };
    hxe_uart_deliver(&u.end, &f, sched.now);
    run_to(sched.now + HXE_MS(3));
    HXREQUIRE_EQ_INT(u.n, 1);
    HXCHECK_EQ_INT(u.s[0], 'a');
    f.data = '.';
    hxe_uart_deliver(&u.end, &f, sched.now);
    HXCHECK(run_to_break(sched.now + HXE_MS(5)));
    HXCHECK_EQ_STR(u.s, "a.");
}

HXTEST(uart_framing_error) {
    boot(fw_tick_hex);
    uartrec u; attach(&u);
    run_to(HXE_MS(12));
    hxe_uart_frame f = { .data = 'a', .bit_time = CYCLES(136), .bits = 8, .stop = 1 };   /* 115200 into 9600 */
    hxe_uart_deliver(&u.end, &f, sched.now);
    run_to(sched.now + HXE_MS(3));
    HXREQUIRE_EQ_INT(u.n, 1);
    HXCHECK(u.s[0] != 'a');
}

HXTEST(fast_pwm_duty) {
    boot(fw_pwm_hex);
    pinrec oc; watch(&oc, "D6");
    run_to(HXE_MS(1));
    HXREQUIRE(oc.n > 10);
    /* clk/8: a tick is 0.5 us; high from BOTTOM to the edge leaving OCR0A = 64 (65 ticks), period 256 ticks */
    int checked = 0;
    for (int i = 3; i + 2 < oc.n; i++) {
        if (!oc.lvl[i]) continue;
        HXCHECK_EQ_UINT(oc.t[i + 1] - oc.t[i], HXE_NS(32500));
        HXCHECK_EQ_UINT(oc.t[i + 2] - oc.t[i], HXE_US(128));
        checked++;
    }
    HXCHECK(checked >= 5);
    HXCHECK(m->cpu.instructions < 100);         /* PWM in hardware; the CPU sleeps */
}

/* the high and low times of a square wave on a pin, from its recorded edges */
static void check_wave(const pinrec *r, int from, hxe_time high, hxe_time period, int min_periods) {
    int checked = 0;
    for (int i = from; i + 2 < r->n; i++) {
        if (!r->lvl[i]) continue;
        HXCHECK_EQ_UINT(r->t[i + 1] - r->t[i], high);
        HXCHECK_EQ_UINT(r->t[i + 2] - r->t[i], period);
        checked++;
    }
    HXCHECK(checked >= min_periods);
}

HXTEST(timer1_temp_fast_pwm_icr_and_timer2_ctc) {
    boot(fw_timers_hex);
    pinrec oc1a; watch(&oc1a, "D9");
    pinrec oc2a; watch(&oc2a, "D11");
    run_to(HXE_MS(10));
    /* 0x1234 written high byte first, read back low byte first */
    HXCHECK_EQ_INT(m->store[0x4A], 0x34);
    HXCHECK_EQ_INT(m->store[0x4B], 0x12);
    /* fast PWM, TOP = ICR1 = 1999, clk/8 (0.5 us): 1 ms period, high 500 ticks */
    check_wave(&oc1a, 2, HXE_US(250), HXE_MS(1), 5);
    /* CTC toggling every 125 ticks of 8 us: edges 1 ms apart */
    HXREQUIRE(oc2a.n > 6);
    for (int i = 3; i < oc2a.n; i++) HXCHECK_EQ_UINT(oc2a.t[i] - oc2a.t[i - 1], HXE_MS(1));
    /* ICF1 sets at TOP in mode 14, TOV1 too; the debugger's view of TCNT1 is within TOP */
    HXCHECK((m->timer1.tifr & 0x21) == 0x21);
    HXCHECK(hxe_avr_timer_count(&m->timer1) <= 1999);
}

HXTEST(timer1_phase_correct_like_arduino) {
    boot(fw_phase_hex);
    pinrec oc1b; watch(&oc1b, "D10");
    run_to(HXE_MS(20));
    /* 8-bit phase correct, clk/64 (4 us): 510 ticks a period, high from the match counting
       down to the match counting up, 256 ticks */
    check_wave(&oc1b, 2, HXE_US(1024), HXE_US(2040), 5);
}

/* ---- loaders ---- */

HXTEST(ihex_errors) {
    uint8_t mem[64];
    char err[200];
    HXCHECK_EQ_INT((int)hxe_load_ihex(":0100000001FE\n:00000001FF\n", 26, mem, sizeof mem, err, sizeof err), 1);
    HXCHECK_EQ_INT(mem[0], 1);
    HXCHECK(hxe_load_ihex(":0100000001FF\n", 14, mem, sizeof mem, err, sizeof err) < 0);   /* checksum */
    HXCHECK(strstr(err, "checksum") != NULL);
    HXCHECK(hxe_load_ihex(":01004000AA15\n", 14, mem, sizeof mem, err, sizeof err) < 0);   /* past the end */
}

HXTEST(elf_segments) {
    /* a 32-bit little-endian ELF with two PT_LOADs: code at 0, .data's image at 0x10 and its RAM copy at 0x800100 */
    uint8_t img[200] = { 0x7F, 'E', 'L', 'F', 1, 1, 1 };
    img[28] = 52;                               /* e_phoff */
    img[42] = 32; img[44] = 2;                  /* e_phentsize, e_phnum */
    uint8_t *ph = img + 52;
    ph[0] = 1; ph[4] = 120; ph[12] = 0x00; ph[16] = 4;                          /* 4 bytes at 0 */
    ph += 32;
    ph[0] = 1; ph[4] = 124; ph[12] = 0x00; ph[13] = 0x01; ph[14] = 0x80; ph[16] = 2;   /* paddr 0x800100: skipped */
    memcpy(img + 120, "\x0C\x94\x34\x00\xAA\xBB", 6);
    uint8_t mem[64];
    memset(mem, 0xFF, sizeof mem);
    char err[200];
    HXCHECK_EQ_INT((int)hxe_load_elf(img, sizeof img, mem, sizeof mem, 0x800000, err, sizeof err), 4);
    HXCHECK_EQ_INT(mem[0], 0x0C);
    HXCHECK_EQ_INT(mem[3], 0x00);
    HXCHECK_EQ_INT(mem[4], 0xFF);
}

/* ---- honesty ---- */

static char logged[1024];
static void capture(void *ctx, hxe_log_level lvl, const char *msg) {
    (void)ctx; (void)lvl;
    strncat(logged, msg, sizeof logged - strlen(logged) - 2);
    strcat(logged, "\n");
}

HXTEST(unmodelled_register_is_reported_once) {
    /* LDI r16, 1; STS 0x50 (ACSR), r16; STS 0x50, r16; LDS r17, 0x50; BREAK */
    static const char prog[] =
        ":10000000" "01E0" "0093" "5000" "0093" "5000" "1091" "5000" "9895" "XX\n";
    char hex[64];
    /* fill in the checksum */
    unsigned sum = 0x10;
    const uint8_t bytes[16] = { 0x01, 0xE0, 0x00, 0x93, 0x50, 0x00, 0x00, 0x93, 0x50, 0x00, 0x10, 0x91, 0x50, 0x00, 0x98, 0x95 };
    for (int i = 0; i < 16; i++) sum += bytes[i];
    snprintf(hex, sizeof hex, "%.41s%02X\n:00000001FF\n", prog, (unsigned)(-sum & 0xFF));
    logged[0] = 0;
    hxe_log_set(capture, NULL);
    boot(hex);
    HXCHECK(run_to_break(HXE_MS(1)));
    hxe_log_set(NULL, NULL);
    HXCHECK_EQ_INT(m->cpu.r[17], 1);            /* it kept what was written */
    HXREQUIRE(strstr(logged, "ACSR") != NULL);
    HXCHECK(strstr(logged, "the analog comparator") != NULL);
    HXCHECK(strstr(strstr(logged, "ACSR") + 1, "ACSR") == NULL);    /* once, for three accesses */
}

HXTESTS_MAIN()
