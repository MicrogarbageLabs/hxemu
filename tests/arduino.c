/* tests/arduino.c -- Arduino board definitions read from an installed core
 * (tests/arduino/, a stand-in written for these tests): boards.txt with its
 * menus and placeholders, pins_arduino.h with an #include, the newest version
 * picked; a board built from an FQBN with its bootloader (power-on goes
 * straight to the sketch, the reset button waits in the bootloader first),
 * Arduino's pin names, the room left for a sketch; the WDTON fuse; IVSEL.
 * hxci tests. */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "arduino"
#define _DEFAULT_SOURCE        /* realpath */
#include "hxtests.h"
#include "board/hxe_board.h"
#include "fw_images.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* tests/arduino, from this file's own path (the tests run from the project's root) */
static const char *data_dir(void) {
    static char d[1024];
    char rel[1024];
    const char *f = __FILE__, *slash = strrchr(f, '/');
    snprintf(rel, sizeof rel, "%.*s/arduino", slash ? (int)(slash - f) : 5, slash ? f : "tests");
    if (!realpath(rel, d)) snprintf(d, sizeof d, "%s", rel);
    return d;
}

static char path_buf[1200];
static const char *path(const char *name) {
    snprintf(path_buf, sizeof path_buf, "%s/%s", hxtests_dir(), name);
    return path_buf;
}
static void write_file(const char *name, const char *text) {
    FILE *f = fopen(path(name), "wb");
    HXREQUIRE(f != NULL);
    fputs(text, f);
    fclose(f);
}

static char traced[4096];
static void to_traced(void *ctx, const char *line) {
    (void)ctx;
    strncat(traced, line, sizeof traced - strlen(traced) - 2);
    strcat(traced, "\n");
}
static char out[512];
static void to_out(void *ctx, uint8_t b, hxe_time t) {
    (void)ctx; (void)t;
    size_t n = strlen(out);
    if (n + 1 < sizeof out) { out[n] = (char)b; out[n + 1] = 0; }
}

static hxe_board *board(const char *cfg_body, char *err, size_t errlen) {
    char cfg[2048];
    snprintf(cfg, sizeof cfg, "[chip.ard]\narduino = \"%s\"\n%s", data_dir(), cfg_body);
    write_file("board.cfg", cfg);
    hxe_board *b = hxe_board_new();
    HXREQUIRE(b != NULL);
    if (hxe_board_add_file(b, path("board.cfg"), err, errlen) || hxe_board_build(b, err, errlen)) { hxe_board_free(b); return NULL; }
    traced[0] = out[0] = 0;
    b->print = to_traced;
    b->console.out = to_out;
    return b;
}

static void check_pin(const hxe_arduino *a, const char *name, char port, int bit) {
    const hxe_arduino_pin *p = hxe_arduino_pin_get(a, name);
    if (!p || p->port != port || p->bit != bit)
        hxtests_note("%s: %c%d", name, p && p->port ? p->port : '-', p ? p->bit : -1);
    HXCHECK(p && p->port == port && p->bit == bit);
}

HXTEST(uno_from_boards_txt_and_pins_arduino_h) {
    static hxe_arduino a;
    char err[512] = "";
    int rc = hxe_arduino_load(&a, "arduino:avr:uno", data_dir(), err, sizeof err);
    if (rc) hxtests_note("%s", err);
    HXREQUIRE_EQ_INT(rc, 0);
    HXCHECK(strstr(a.dir, "1.8.6") != NULL);               /* the newest of 1.8.2 and 1.8.6 */
    HXCHECK_EQ_STR(a.variant_err, "");
    HXCHECK_EQ_STR(a.name, "Arduino Uno");
    HXCHECK_EQ_STR(a.mcu, "atmega328p");
    HXCHECK_EQ_UINT(a.f_cpu, 16000000);
    HXCHECK_EQ_INT(a.lfuse, 0xFF);
    HXCHECK_EQ_INT(a.hfuse, 0xDE);
    HXCHECK_EQ_INT(a.efuse, 0xFD);
    HXCHECK_EQ_INT(a.max_size, 32256);
    HXCHECK(strstr(a.bootloader, "bootloaders/standin/boot_atmega328p.hex") != NULL);   /* {build.mcu} filled in */
    check_pin(&a, "D0", 'D', 0);
    check_pin(&a, "D8", 'B', 0);
    check_pin(&a, "D13", 'B', 5);
    check_pin(&a, "D14", 'C', 0);                          /* past the #if branch the reader skips */
    check_pin(&a, "A0", 'C', 0);
    check_pin(&a, "A5", 'C', 5);
    check_pin(&a, "LED_BUILTIN", 'B', 5);
    check_pin(&a, "SDA", 'C', 4);
    check_pin(&a, "SCL", 'C', 5);
    check_pin(&a, "SS", 'B', 2);
    check_pin(&a, "SCK", 'B', 5);
    HXCHECK(hxe_arduino_pin_get(&a, "D20") == NULL);
    HXCHECK_EQ_STR(hxe_arduino_pin_name(&a, 'B', 5), "D13");
    HXCHECK_EQ_STR(hxe_arduino_pin_name(&a, 'C', 0), "A0");
}

HXTEST(menus_includes_and_mistakes) {
    static hxe_arduino a;
    char err[512] = "";
    HXREQUIRE_EQ_INT(hxe_arduino_load(&a, "arduino:avr:nano", data_dir(), err, sizeof err), 0);
    HXCHECK_EQ_INT(a.hfuse, 0xDE);                         /* the menu's first option */
    HXCHECK(a.bootloader[0]);
    check_pin(&a, "D13", 'B', 5);                          /* from the standard variant it includes */
    const hxe_arduino_pin *a6 = hxe_arduino_pin_get(&a, "A6");
    HXREQUIRE(a6 != NULL);
    HXCHECK(a6->port == 0 && a6->adc == 6);                /* analog only */
    HXREQUIRE_EQ_INT(hxe_arduino_load(&a, "arduino:avr:nano:cpu=atmega328old", data_dir(), err, sizeof err), 0);
    HXCHECK_EQ_INT(a.hfuse, 0xDA);
    HXCHECK(!a.bootloader[0]);                             /* named, but not in this core */
    HXREQUIRE_EQ_INT(hxe_arduino_load(&a, "arduino:avr:pro:cpu=8MHzatmega328", data_dir(), err, sizeof err), 0);
    HXCHECK_EQ_UINT(a.f_cpu, 8000000);
    static const struct { const char *fqbn, *want; } bad[] = {
        { "arduino:avr:nano:cpu=nope", "menu cpu has no option nope" },
        { "arduino:avr:nano:speed=x", "has no menu speed" },
        { "arduino:avr:leonardo", "no board leonardo" },
        { "arduino:sam:due", "no Arduino core arduino:sam" },
        { "uno", "VENDOR:ARCH:BOARD" },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err[0] = 0;
        HXCHECK(hxe_arduino_load(&a, bad[i].fqbn, data_dir(), err, sizeof err) != 0);
        if (!strstr(err, bad[i].want)) hxtests_note("%s: \"%s\"", bad[i].fqbn, err);
        HXCHECK(strstr(err, bad[i].want) != NULL);
    }
}

/* PB0 rises 10 ms after tick.hex starts (fw/tick.c); the probe's trace says when */
static double rise_after(double t0) {
    for (const char *p = traced; (p = strstr(p, " pb0 1")); p++) {
        const char *line = p;
        while (line > traced && line[-1] != '\n') line--;
        double t = atof(line);
        if (t > t0) return t;
    }
    return -1;
}

HXTEST(bootloader_power_on_and_reset_button) {
    write_file("tick.hex", fw_tick_hex);
    char err[512] = "";
    hxe_board *b = board("fqbn = arduino:avr:uno\nfirmware = tick.hex\n[device.pb0]\ntype = probe\npin = D8\n", err, sizeof err);
    if (!b) hxtests_note("%s", err);
    HXREQUIRE(b != NULL);
    HXCHECK(b->bootloader);
    HXCHECK_EQ_UINT(b->chip->cpu.reset_pc, 0x3F00);        /* BOOTRST, BOOTSZ = 11: byte 0x7E00 */
    HXCHECK_EQ_STR(hxe_board_pin_alias(b, "PB5"), "D13");
    HXREQUIRE_EQ_INT(hxe_board_stimulus(b, "30ms ard.reset\n", "s", err, sizeof err), 0);
    hxe_board_run(b, HXE_MS(200));
    double first = rise_after(0), again = rise_after(0.03);
    hxtests_note("PB0 rose at %.6f and, after the reset button, %.6f; console \"%s\"", first, again, out);
    HXCHECK(first > 0.010 && first < 0.0102);              /* power-on: the bootloader jumps straight to the sketch */
    HXCHECK(strchr(out, 'B') != NULL);                     /* the reset button: the bootloader ran */
    HXCHECK(again > 0.030 + 0.064 + 0.010 && again < 0.030 + 0.064 + 0.0105);   /* its 64 ms wait, then the sketch */
    HXCHECK_EQ_UINT(b->chip->wdt.resets, 1);
    hxe_board_free(b);

    /* bootloader = no: reset starts the sketch at once */
    b = board("fqbn = arduino:avr:uno\nbootloader = no\nfirmware = tick.hex\n[device.pb0]\ntype = probe\npin = D8\n", err, sizeof err);
    HXREQUIRE(b != NULL);
    HXCHECK(!b->bootloader);
    HXCHECK_EQ_UINT(b->chip->cpu.reset_pc, 0);
    HXREQUIRE_EQ_INT(hxe_board_stimulus(b, "30ms ard.reset\n", "s", err, sizeof err), 0);
    hxe_board_run(b, HXE_MS(100));
    again = rise_after(0.03);
    HXCHECK(again > 0.040 && again < 0.0402);
    hxe_board_free(b);
}

HXTEST(arduino_pin_names_in_a_board) {
    write_file("adc.hex", fw_adc_hex);
    char err[512] = "";
    hxe_board *b = board("fqbn = arduino:avr:nano\nfirmware = adc.hex\n"
                         "[device.led]\ntype = led\npin = LED_BUILTIN\n"
                         "[device.pot]\ntype = analog\npin = A6\nvolts = 2.0\n"
                         "[device.i2c]\ntype = pullup\npin = SDA\n", err, sizeof err);
    if (!b) hxtests_note("%s", err);
    HXREQUIRE(b != NULL);
    HXCHECK(hxe_board_dev_get(b, "led")->net == &b->chip->portb.net[5]);
    HXCHECK_EQ_INT(hxe_board_dev_get(b, "pot")->channel, 6);
    HXCHECK(hxe_board_dev_get(b, "pot")->net == NULL);     /* A6 has no port pin */
    HXCHECK(hxe_board_dev_get(b, "i2c")->net == &b->chip->portc.net[4]);
    HXCHECK(hxe_board_pin(b, "A6") == NULL);
    HXCHECK(hxe_board_pin(b, "ard.D2") == &b->chip->portd.net[2]);
    HXCHECK(hxe_board_pin(b, "PB5") == &b->chip->portb.net[5]);
    HXCHECK_EQ_STR(hxe_board_pin_alias(b, "PC4"), "A4");
    HXCHECK_EQ_STR(hxe_board_pin_alias(b, "PC6"), "");
    HXCHECK(hxe_avr_adc_volts(&b->chip->adc, 6, 0) == 2.0);
    hxe_board_free(b);
}

static void expect_error(const char *body, const char *want) {
    char err[512] = "";
    hxe_board *b = board(body, err, sizeof err);
    if (b) { hxe_board_free(b); err[0] = 0; }
    if (!strstr(err, want)) hxtests_note("wanted \"%s\", got \"%s\"", want, err);
    HXCHECK(strstr(err, want) != NULL);
}

HXTEST(boards_the_emulator_cant_be) {
    write_file("hello.hex", fw_hello_hex);
    write_file("big.hex", ":01790000AADC\n:00000001FF\n");    /* a byte at 0x7900, past a Nano's 30720 */
    expect_error("fqbn = arduino:avr:mega\nfirmware = hello.hex\n", "is an atmega2560");
    expect_error("fqbn = arduino:avr:nano\nfirmware = big.hex\n", "leaves 30720 for a sketch");
    expect_error("fqbn = arduino:avr:nano:cpu=atmega328old\nbootloader = yes\nfirmware = hello.hex\n", "has no bootloader file");
    expect_error("type = atmega328p\nfirmware = hello.hex\n", "arduino goes with fqbn");
}

HXTEST(wdton_fuse_keeps_the_watchdog_on) {
    write_file("tick.hex", fw_tick_hex);
    char err[512] = "";
    hxe_board *b = board("fqbn = arduino:avr:hxwdt\nfirmware = tick.hex\n", err, sizeof err);
    if (!b) hxtests_note("%s", err);
    HXREQUIRE(b != NULL);
    HXCHECK(b->chip->wdt.always_on);
    hxe_board_run(b, HXE_MS(50));                          /* tick.hex never feeds it: a reset every 16 ms */
    HXCHECK_EQ_UINT(b->chip->wdt.resets, 3);
    HXCHECK(b->chip->wdt.wdtcsr & 0x08);                   /* WDE, and nothing turns it off */
    hxe_board_free(b);
}

HXTEST(ivsel_moves_the_vectors_with_its_timed_sequence) {
    hxe_sched s;
    hxe_sched_init(&s);
    hxe_m328p *m = hxe_m328p_create(&s, 16000000);
    HXREQUIRE(m != NULL);
    hxe_access acc = { .kind = HXE_ACC_DATA };
    hxe_write8(&m->data, 0x55, 0x02, &acc);                /* IVSEL without IVCE: refused */
    HXCHECK_EQ_UINT(m->cpu.vec_base, 0);
    hxe_write8(&m->data, 0x55, 0x01, &acc);                /* IVCE, then IVSEL within 4 cycles */
    hxe_write8(&m->data, 0x55, 0x02, &acc);
    HXCHECK_EQ_UINT(m->cpu.vec_base, hxe_m328p_boot_start(m));
    HXCHECK_EQ_UINT(hxe_m328p_boot_start(m), 0x3800);      /* the default high fuse: BOOTSZ = 00, 2048 words */
    hxe_write8(&m->data, 0x55, 0x01, &acc);
    hxe_sched_run(&s, NULL, HXE_US(1));                    /* the window passes */
    hxe_write8(&m->data, 0x55, 0x00, &acc);
    HXCHECK_EQ_UINT(m->cpu.vec_base, hxe_m328p_boot_start(m));
    hxe_m328p_reset(m, HXE_M328P_EXTRF);
    HXCHECK_EQ_UINT(m->cpu.vec_base, 0);                   /* reset clears IVSEL */
    hxe_m328p_destroy(m);
    hxe_sched_free(&s);
}

HXTESTS_MAIN()
