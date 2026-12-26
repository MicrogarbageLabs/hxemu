/* tools/hxemu_run.c -- hxemu with no window: a chip, its firmware, its UART on
 * this terminal, and pin traces, for scripts and CI.
 *
 *   hxemu-run [options] FIRMWARE.hex|FIRMWARE.elf
 *     --mcu NAME        the chip (atmega328p, the default)
 *     --clock HZ        its clock: 16MHz (the default), 8000000, 20MHz...
 *     --time T          stop after T of simulated time (2s, 500ms, 100us);
 *                       without it, run until main returns (BREAK) or forever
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
 * Exits 0 when the run ends (time up, or the firmware's BREAK), 1 if the
 * EEPROM or WAV file can't be written, 2 on bad arguments or firmware that won't load. */
#define _POSIX_C_SOURCE 200809L   /* nanosleep, select, read */
#include "core/hxe_load.h"
#include "core/hxe_log.h"
#include "dev/hxe_bme280.h"
#include "dev/hxe_buzzer.h"
#include "dev/hxe_term.h"
#include "dev/hxe_wav.h"
#include "mcu/hxe_m328p.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <sys/select.h>
#include <unistd.h>
#endif

static void usage(void) {
    fputs("usage: hxemu-run [--mcu atmega328p] [--clock 16MHz] [--time T] [--uart0 stdio|none]\n"
          "                 [--trace PIN]... [--analog A0=2.5]... [--avcc V] [--aref V]\n"
          "                 [--bme280 T,P,H] [--buzzer PIN [--wav FILE]] [--eeprom FILE]"
          "                 [--realtime] [--stats] [-q] FIRMWARE.hex|.elf\n", stderr);
    exit(2);
}

/* "16MHz", "8000000", "32.768kHz" */
static uint64_t parse_hz(const char *s) {
    char *end;
    double v = strtod(s, &end);
    if (end == s || v <= 0) return 0;
    if (!strcmp(end, "MHz") || !strcmp(end, "M")) v *= 1e6;
    else if (!strcmp(end, "kHz") || !strcmp(end, "k")) v *= 1e3;
    else if (*end && strcmp(end, "Hz")) return 0;
    return (uint64_t)(v + 0.5);
}

/* "2s", "500ms", "100us", "20ns" */
static hxe_time parse_time(const char *s) {
    char *end;
    double v = strtod(s, &end);
    if (end == s || v < 0) return 0;
    double scale = (double)HXE_FS_PER_S;
    if (!strcmp(end, "ms")) scale = 1e12;
    else if (!strcmp(end, "us")) scale = 1e9;
    else if (!strcmp(end, "ns")) scale = 1e6;
    else if (*end && strcmp(end, "s")) return 0;
    return (hxe_time)(v * scale);
}

static double wall(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

/* ---- the terminal on USART0 ---- */

static void to_stdout(void *ctx, uint8_t b, hxe_time t) {
    (void)ctx; (void)t;
    fputc(b, stdout);
    if (b == '\n') fflush(stdout);
}

static hxe_uart_frame usart_format(void *ctx) {
    hxe_avr_usart *u = ctx;
    unsigned z = ((u->ucsrc >> 1) & 3) | ((u->ucsrb & 4) ? 4 : 0);
    unsigned p = (u->ucsrc >> 4) & 3;
    return (hxe_uart_frame){ .bit_time = hxe_avr_usart_bit_time(u), .bits = (uint8_t)(z == 7 ? 9 : 5 + (z & 3)),
                             .parity = (uint8_t)(p == 3 ? 1 : p == 2 ? 2 : 0), .stop = (u->ucsrc & 8) ? 2 : 1 };
}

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
    hxe_sched_at(h->s, &h->ev, when + HXE_MS(1));
}

/* ---- pin traces ---- */

typedef struct { hxe_net_listener l; const char *name; } trace;

static void on_trace(void *ctx, hxe_net *n, hxe_level lvl, hxe_time t) {
    trace *tr = ctx;
    (void)n;
    fprintf(stderr, "%.9f %s %s\n", hxe_seconds(t), tr->name, hxe_level_name(lvl));
}

int main(int argc, char **argv) {
    const char *mcu = "atmega328p", *fw = NULL, *uart0 = "stdio";
    uint64_t hz = 16000000;
    hxe_time limit = HXE_NEVER;
    bool realtime = false, stats = false;
    const char *traces[16];
    int ntraces = 0;
    struct { int ch; double v; } analog[8];
    int nanalog = 0;
    double avcc = 5.0, aref = 0.0;
    const char *eeprom = NULL, *buzzer = NULL, *wav = NULL;
    double env[3];
    bool bme = false;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--mcu") && i + 1 < argc) mcu = argv[++i];
        else if (!strcmp(a, "--clock") && i + 1 < argc) { if (!(hz = parse_hz(argv[++i]))) usage(); }
        else if (!strcmp(a, "--time") && i + 1 < argc) { if (!(limit = parse_time(argv[++i]))) usage(); }
        else if (!strcmp(a, "--uart0") && i + 1 < argc) uart0 = argv[++i];
        else if (!strcmp(a, "--trace") && i + 1 < argc) { if (ntraces < 16) traces[ntraces++] = argv[++i]; }
        else if (!strcmp(a, "--analog") && i + 1 < argc) {
            const char *v = argv[++i], *eq = strchr(v, '=');
            char *end;
            int ch = -1;
            if (eq && (v[0] == 'A' || v[0] == 'a')) {
                const char *num = !strncmp(v, "ADC", 3) || !strncmp(v, "adc", 3) ? v + 3 : v + 1;
                ch = (int)strtol(num, &end, 10);
                if (end != eq || ch < 0 || ch > 7) ch = -1;
            }
            double volts = eq ? strtod(eq + 1, &end) : 0;
            if (ch < 0 || !eq || *end || nanalog == 8) usage();
            analog[nanalog].ch = ch;
            analog[nanalog++].v = volts;
        }
        else if (!strcmp(a, "--avcc") && i + 1 < argc) avcc = atof(argv[++i]);
        else if (!strcmp(a, "--aref") && i + 1 < argc) aref = atof(argv[++i]);
        else if (!strcmp(a, "--eeprom") && i + 1 < argc) eeprom = argv[++i];
        else if (!strcmp(a, "--bme280") && i + 1 < argc) {
            if (sscanf(argv[++i], "%lf,%lf,%lf", &env[0], &env[1], &env[2]) != 3) usage();
            bme = true;
        }
        else if (!strcmp(a, "--buzzer") && i + 1 < argc) buzzer = argv[++i];
        else if (!strcmp(a, "--wav") && i + 1 < argc) wav = argv[++i];
        else if (!strcmp(a, "--realtime")) realtime = true;
        else if (!strcmp(a, "--stats")) stats = true;
        else if (!strcmp(a, "-q") || !strcmp(a, "--quiet")) hxe_log_threshold(HXE_ERROR);
        else if (a[0] == '-' && a[1]) usage();
        else if (!fw) fw = a;
        else usage();
    }
    if (!fw) usage();
    if (strcmp(mcu, "atmega328p")) { fprintf(stderr, "hxemu-run: unknown chip %s (atmega328p is the one so far)\n", mcu); return 2; }

    hxe_sched s;
    hxe_sched_init(&s);
    hxe_m328p *m = hxe_m328p_create(&s, hz);
    char err[256];
    if (hxe_load_file(fw, m->flash, sizeof m->flash, 0x800000, err, sizeof err) <= 0) {
        fprintf(stderr, "hxemu-run: %s\n", err[0] ? err : "the firmware is empty");
        return 2;
    }

    hxe_term term;
    host_poll host = { .s = &s, .realtime = realtime, .wall0 = wall() };
    if (!strcmp(uart0, "stdio")) {
        hxe_term_init(&term, &s);
        term.out = to_stdout;
        term.fmt = usart_format;
        term.fmt_ctx = &m->usart0;
        hxe_uart_connect(&term.end, &m->usart0.end);
        host.term = &term;
        host.stdin_open = true;
    } else if (strcmp(uart0, "none")) usage();
    if (host.stdin_open || realtime) {
        hxe_event_init(&host.ev, poll_host, &host);
        hxe_sched_at(&s, &host.ev, HXE_MS(1));
    }

    if (eeprom) {
        FILE *f = fopen(eeprom, "rb");
        if (f) {
            size_t n = fread(m->eeprom, 1, sizeof m->eeprom, f);
            fclose(f);
            if (n < sizeof m->eeprom)
                fprintf(stderr, "hxemu-run: %s: %zu bytes; the rest of the EEPROM stays erased\n", eeprom, n);
        }
    }
    m->adc.avcc = avcc;
    m->adc.aref = aref;
    for (int i = 0; i < nanalog; i++) hxe_avr_adc_set_volts(&m->adc, analog[i].ch, analog[i].v);

    trace tr[16];
    for (int i = 0; i < ntraces; i++) {
        hxe_net *n = hxe_m328p_pin(m, traces[i]);
        if (!n) { fprintf(stderr, "hxemu-run: no pin %s\n", traces[i]); return 2; }
        tr[i].name = traces[i];
        hxe_net_listen(n, &tr[i].l, on_trace, &tr[i]);
    }

    static hxe_bme280 sensor;
    if (bme) {
        hxe_bme280_init(&sensor, "bme280", &s, 0x76);
        sensor.temp_c = env[0];
        sensor.press_pa = env[1];
        sensor.hum_rh = env[2];
        hxe_i2c_attach(&m->twi.bus, &sensor.i2c);
    }
    static hxe_buzzer bz;
    static hxe_wav wavf;
    if (wav && !buzzer) { fprintf(stderr, "hxemu-run: --wav needs --buzzer PIN\n"); return 2; }
    if (buzzer) {
        hxe_net *n = hxe_m328p_pin(m, buzzer);
        if (!n) { fprintf(stderr, "hxemu-run: no pin %s\n", buzzer); return 2; }
        hxe_buzzer_init(&bz, "buzzer", n, &s);
        if (wav) {
            if (hxe_wav_open(&wavf, wav)) { fprintf(stderr, "hxemu-run: can't write %s\n", wav); return 2; }
            hxe_buzzer_stream(&bz, hxe_wav_sink(&wavf), 48000, 480);
        }
    }

    hxe_runner r = hxe_avr_runner(&m->cpu);
    double w0 = wall();
    while (s.now < limit && m->cpu.state != HXE_AVR_STOPPED) {
        hxe_time slice = limit - s.now < HXE_MS(100) ? limit : s.now + HXE_MS(100);
        hxe_sched_run(&s, &r, slice);
    }
    fflush(stdout);
    double w1 = wall();

    if (m->cpu.stop == HXE_AVR_STOP_BREAK && !stats)
        fprintf(stderr, "hxemu-run: BREAK at 0x%04X after %.6f s (main returned)\n", (unsigned)(m->cpu.pc * 2), hxe_seconds(s.now));
    if (stats) {
        double secs = w1 - w0;
        fprintf(stderr, "hxemu-run: %.6f s simulated in %.3f s; %llu cycles, %llu instructions (%.1f MIPS)%s\n",
                hxe_seconds(s.now), secs, (unsigned long long)m->cpu.cycles, (unsigned long long)m->cpu.instructions,
                secs > 0 ? (double)m->cpu.instructions / secs / 1e6 : 0.0,
                m->cpu.stop == HXE_AVR_STOP_BREAK ? "; stopped at BREAK" : "");
    }
    int rc = 0;
    if (wav) {
        hxe_buzzer_flush(&bz, s.now);
        if (hxe_wav_close(&wavf)) { fprintf(stderr, "hxemu-run: writing %s failed\n", wav); rc = 1; }
    }
    if (eeprom && m->ee.dirty) {
        FILE *f = fopen(eeprom, "wb");
        if (!f || fwrite(m->eeprom, 1, sizeof m->eeprom, f) != sizeof m->eeprom) {
            fprintf(stderr, "hxemu-run: can't write %s\n", eeprom);
            rc = 1;
        }
        if (f) fclose(f);
    }
    hxe_m328p_destroy(m);
    hxe_sched_free(&s);
    return rc;
}
