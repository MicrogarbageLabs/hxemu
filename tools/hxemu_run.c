/* tools/hxemu_run.c -- hxemu with no window: a board (a file, or one built
 * from these options), its firmware, USART0 on this terminal, and traces, for
 * scripts and CI.
 *
 *   hxemu-run [options] [FIRMWARE.hex|FIRMWARE.elf]
 *     --board FILE      the board file (src/board/hxe_board.h has the format);
 *                       the options below add to it and win over it
 *     --stimulus FILE   timed events: button presses, voltages, serial input
 *     --mcu NAME        the chip (atmega328p, the default)
 *     --clock HZ        its clock: 16MHz (the default), 8000000, 20MHz...
 *     --time T          stop after T of simulated time (2s, 500ms, 100us);
 *                       without it, run until main returns (BREAK), a
 *                       stimulus stop, or forever
 *     --uart0 MODE      stdio (the default): the USART on stdout and stdin; none
 *     --trace PIN       print each change on PIN (PB5, D13, A0); repeatable
 *     --analog CH=V     a fixed voltage on an ADC input (A0=2.5, ADC7=1.2); repeatable
 *     --avcc V          AVcc, the ADC's default reference (5 by default)
 *     --aref V          what's on the AREF pin (nothing by default)
 *     --bme280 T,P,H    a BME280 at 0x76 on the TWI bus: degrees C, Pa, %RH
 *     --buzzer PIN      a buzzer on PIN; with --wav FILE its sound goes to a
 *                       WAV file (48 kHz, 16-bit, mono)
 *     --eeprom FILE     the EEPROM's contents: read at the start if FILE exists,
 *                       written back at the end if the firmware changed them
 *     --realtime        keep simulated time with the wall clock (else as fast as it goes)
 *     --stats           print the run's figures at the end
 *     -q, --quiet       no warnings from the emulator
 *
 * Exits 0 when the run ends (time up, the firmware's BREAK, a stimulus stop),
 * 1 if the EEPROM or WAV file can't be written, 2 on bad arguments, a bad
 * board or stimulus file, or firmware that won't load. */
#define _POSIX_C_SOURCE 200809L   /* nanosleep, select, read */
#include "board/hxe_board.h"
#include "core/hxe_log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <sys/select.h>
#include <unistd.h>
#endif

static void usage(void) {
    fputs("usage: hxemu-run [--board FILE] [--stimulus FILE] [--mcu atmega328p] [--clock 16MHz]\n"
          "                 [--time T] [--uart0 stdio|none] [--trace PIN]... [--analog A0=2.5]...\n"
          "                 [--avcc V] [--aref V] [--bme280 T,P,H] [--buzzer PIN [--wav FILE]]\n"
          "                 [--eeprom FILE] [--realtime] [--stats] [-q] [FIRMWARE.hex|.elf]\n", stderr);
    exit(2);
}

static double wall(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

/* the options' own board sections, as INI text */
static char opts[16384];
static size_t nopts;
static void add(const char *fmt, ...) HXE_PRINTF(1, 2);
static void add(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(opts + nopts, sizeof opts - nopts, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof opts - nopts) { fputs("hxemu-run: too many options\n", stderr); exit(2); }
    nopts += (size_t)n;
}
/* a value in quotes, so '#' or ';' in a path isn't a comment */
static const char *q(const char *s) {
    if (strchr(s, '"') || strchr(s, '\n')) { fprintf(stderr, "hxemu-run: %s: no quotes or newlines, please\n", s); exit(2); }
    return s;
}

/* ---- the terminal on USART0 ---- */

static void to_stdout(void *ctx, uint8_t b, hxe_time t) {
    (void)ctx; (void)t;
    fputc(b, stdout);
    if (b == '\n') fflush(stdout);
}

static void to_stderr(void *ctx, const char *line) { (void)ctx; fprintf(stderr, "%s\n", line); }

typedef struct {
    hxe_sched *s;
    hxe_event  ev;
    hxe_term  *term;
    bool       stdin_open, realtime;
    double     wall0;
} host_poll;

/* every millisecond of simulated time: stdin into the terminal; the wall clock, if pacing */
static void poll_host(void *ctx, hxe_time when) {
    host_poll *h = ctx;
#ifndef _WIN32
    if (h->stdin_open && h->term && h->term->qlen < 128) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(0, &fds);
        struct timeval tv = { 0, 0 };
        if (select(1, &fds, NULL, NULL, &tv) > 0) {
            uint8_t buf[64];
            ssize_t n = read(0, buf, sizeof buf);
            if (n <= 0) h->stdin_open = false;
            else hxe_term_send(h->term, buf, (unsigned)n);
        }
    }
#endif
    if (h->realtime) {
        double ahead = hxe_seconds(when) - (wall() - h->wall0);
        if (ahead > 0.002) {
            struct timespec ts = { 0, (long)(ahead * 1e9) };
            nanosleep(&ts, NULL);
        }
    }
    if (!h->stdin_open && !h->realtime) return;
    hxe_sched_at(h->s, &h->ev, when + HXE_MS(1));
}

int main(int argc, char **argv) {
    const char *board = NULL, *stimulus = NULL, *uart0 = "stdio", *wav = NULL, *buzzer = NULL;
    hxe_time limit = HXE_NEVER;
    bool realtime = false, stats = false;
    int ntrace = 0, nanalog = 0;

    add("[chip]\n");
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--board") && v) { board = v; i++; }
        else if (!strcmp(a, "--stimulus") && v) { stimulus = v; i++; }
        else if (!strcmp(a, "--mcu") && v) { add("type = \"%s\"\n", q(v)); i++; }
        else if (!strcmp(a, "--clock") && v) { add("clock = \"%s\"\n", q(v)); i++; }
        else if (!strcmp(a, "--avcc") && v) { add("avcc = \"%s\"\n", q(v)); i++; }
        else if (!strcmp(a, "--aref") && v) { add("aref = \"%s\"\n", q(v)); i++; }
        else if (!strcmp(a, "--eeprom") && v) { add("eeprom = \"%s\"\n", q(v)); i++; }
        else if (!strcmp(a, "--time") && v) { if (hxe_parse_time(v, &limit)) usage(); i++; }
        else if (!strcmp(a, "--uart0") && v) { uart0 = v; i++; }
        else if (!strcmp(a, "--trace") && v) {
            add("[device.%s]\ntype = probe\npin = \"%s\"\n[chip]\n", q(v), q(v)); ntrace++; i++;
        }
        else if (!strcmp(a, "--analog") && v) {
            const char *eq = strchr(v, '=');
            if (!eq || eq == v || (size_t)(eq - v) > 8) usage();
            add("[device.analog%d]\ntype = analog\npin = \"%.*s\"\nvolts = \"%s\"\n[chip]\n",
                nanalog++, (int)(eq - v), q(v), q(eq + 1));
            i++;
        }
        else if (!strcmp(a, "--bme280") && v) {
            double t, p, h;
            if (sscanf(v, "%lf,%lf,%lf", &t, &p, &h) != 3) usage();
            add("[device.bme280]\ntype = bme280\nbus = twi\ntemperature = %.17g\npressure = %.17g\nhumidity = %.17g\n[chip]\n", t, p, h);
            i++;
        }
        else if (!strcmp(a, "--buzzer") && v) { buzzer = v; i++; }
        else if (!strcmp(a, "--wav") && v) { wav = v; i++; }
        else if (!strcmp(a, "--realtime")) realtime = true;
        else if (!strcmp(a, "--stats")) stats = true;
        else if (!strcmp(a, "-q") || !strcmp(a, "--quiet")) hxe_log_threshold(HXE_ERROR);
        else if (a[0] == '-' && a[1]) usage();
        else add("firmware = \"%s\"\n", q(a));
    }
    if (wav && !buzzer) { fprintf(stderr, "hxemu-run: --wav needs --buzzer PIN\n"); return 2; }
    if (buzzer) {
        add("[device.buzzer]\ntype = buzzer\npin = \"%s\"\n", q(buzzer));
        if (wav) add("wav = \"%s\"\n", q(wav));
    }
    if (strcmp(uart0, "stdio") && strcmp(uart0, "none")) usage();
    (void)ntrace;

    char err[512];
    hxe_board *b = hxe_board_new();
    if (!b) return 2;
    if ((board && hxe_board_add_file(b, board, err, sizeof err)) ||
        hxe_board_add(b, opts, "the command line", ".", err, sizeof err) ||
        hxe_board_build(b, err, sizeof err) ||
        (stimulus && hxe_board_stimulus_file(b, stimulus, err, sizeof err))) {
        fprintf(stderr, "hxemu-run: %s\n", err);
        hxe_board_free(b);
        return 2;
    }
    b->print = to_stderr;

    host_poll host = { .s = &b->sched, .realtime = realtime, .wall0 = wall() };
    if (!strcmp(uart0, "stdio")) {
        b->console.out = to_stdout;
        host.term = &b->console;
        host.stdin_open = true;
    }
    if (host.stdin_open || realtime) {
        hxe_event_init(&host.ev, poll_host, &host);
        hxe_sched_at(&b->sched, &host.ev, HXE_MS(1));
    }

    double w0 = wall();
    while (!b->stopped && b->chip->cpu.state != HXE_AVR_STOPPED) {
        hxe_time end = limit < b->limit ? limit : b->limit;
        if (b->sched.now >= end) break;
        hxe_time slice = end - b->sched.now < HXE_MS(100) ? end : b->sched.now + HXE_MS(100);
        hxe_board_run(b, slice);
    }
    fflush(stdout);
    double w1 = wall();
    hxe_m328p *m = b->chip;

    if (m->cpu.stop == HXE_AVR_STOP_BREAK && !stats)
        fprintf(stderr, "hxemu-run: BREAK at 0x%04X after %.6f s (main returned)\n", (unsigned)(m->cpu.pc * 2),
                hxe_seconds(b->sched.now));
    if (stats) {
        double secs = w1 - w0;
        fprintf(stderr, "hxemu-run: %.6f s simulated in %.3f s; %llu cycles, %llu instructions (%.1f MIPS)%s\n",
                hxe_seconds(b->sched.now), secs, (unsigned long long)m->cpu.cycles,
                (unsigned long long)m->cpu.instructions,
                secs > 0 ? (double)m->cpu.instructions / secs / 1e6 : 0.0,
                m->cpu.stop == HXE_AVR_STOP_BREAK ? "; stopped at BREAK" : b->stopped ? "; stimulus stop" : "");
    }
    hxe_sched_cancel(&b->sched, &host.ev);
    int rc = 0;
    if (hxe_board_close(b, err, sizeof err)) { fprintf(stderr, "hxemu-run: %s\n", err); rc = 1; }
    hxe_board_free(b);
    return rc;
}
