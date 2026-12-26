/* tests/board.c -- board files and stimulus files: a board built from INI
 * text with its firmware, devices and stimulus beside it; events at their
 * times (button presses, pins, serial input, resets, stop); ramps and sines;
 * and the messages for mistakes, with their file and line. hxci tests. */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "board"
#include "hxtests.h"
#include "board/hxe_board.h"
#include "fw_images.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static char path_buf[1024];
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

static char out[2048];
static void to_out(void *ctx, uint8_t b, hxe_time t) {
    (void)ctx; (void)t;
    size_t n = strlen(out);
    if (n + 1 < sizeof out) { out[n] = (char)b; out[n + 1] = 0; }
}
static char traced[4096];
static void to_traced(void *ctx, const char *line) {
    (void)ctx;
    strncat(traced, line, sizeof traced - strlen(traced) - 2);
    strcat(traced, "\n");
}

/* a board from a file in the test's directory; NULL with the message noted */
static hxe_board *load(const char *cfg, char *err, size_t errlen) {
    write_file("board.cfg", cfg);
    hxe_board *b = hxe_board_new();
    HXREQUIRE(b != NULL);
    if (hxe_board_add_file(b, path("board.cfg"), err, errlen) || hxe_board_build(b, err, errlen)) {
        hxe_board_free(b);
        return NULL;
    }
    out[0] = traced[0] = 0;
    b->console.out = to_out;
    b->print = to_traced;
    return b;
}

HXTEST(button_board_with_a_stimulus_file) {
    write_file("button.hex", fw_button_hex);
    write_file("presses.stim",
               "# three presses, 50 ms each\n"
               "10ms    btn.press\n"
               "+50ms   btn.release\n"
               "+50ms   btn.press      ; a comment\n"
               "+50ms   btn.release\n"
               "+50ms   btn.pressed = yes\n"
               "+50ms   btn.pressed = no\n");
    char err[512] = "";
    hxe_board *b = load("[board]\n"
                        "stimulus = presses.stim\n"
                        "time     = 1s\n"
                        "\n"
                        "[chip.uno]\n"
                        "type     = atmega328p\n"
                        "clock    = 16MHz\n"
                        "firmware = button.hex\n"
                        "\n"
                        "[device.btn]\n"
                        "type   = button\n"
                        "pin    = uno.D2\n"
                        "to     = gnd\n"
                        "bounce = 1ms\n"
                        "\n"
                        "[device.led]\n"
                        "type  = led\n"
                        "pin   = D13\n"
                        "trace = yes\n", err, sizeof err);
    if (!b) hxtests_note("%s", err);
    HXREQUIRE(b != NULL);
    hxe_board_run(b, HXE_S(1));
    HXCHECK_EQ_INT(b->chip->cpu.stop, HXE_AVR_STOP_BREAK);
    unsigned p = 0, r = 0;
    HXCHECK(sscanf(out, "P %u R %u", &p, &r) == 2);
    HXCHECK_EQ_INT(p, 3);
    /* the LED's trace: on after the first press is debounced (5 ms of steady samples) */
    const char *on = strstr(traced, " led on");
    HXREQUIRE(on != NULL);
    double t = 0;
    sscanf(on - 11, "%lf", &t);
    HXCHECK(t > 0.014 && t < 0.017);
    HXCHECK(strstr(traced, " led off") != NULL);
    HXCHECK_EQ_INT(hxe_board_close(b, err, sizeof err), 0);
    hxe_board_free(b);
}

HXTEST(pins_serial_input_reset_and_stop) {
    write_file("tick.hex", fw_tick_hex);
    char err[512] = "";
    hxe_board *b = load("[chip.u1]\nfirmware = tick.hex\n[device.scope]\ntype = probe\npin = PD3\n", err, sizeof err);
    if (!b) hxtests_note("%s", err);
    HXREQUIRE(b != NULL);
    HXREQUIRE_EQ_INT(hxe_board_stimulus(b,
        "12ms   u1.uart0 = \"ab\"\n"         /* tick echoes at 9600 */
        "20ms   u1.PD3 = 1\n"
        "21ms   PD3 = z\n"
        "25ms   u1.reset\n"
        "40ms   stop\n"
        "50ms   u1.uart0 = \"never\"\n", "inline", err, sizeof err), 0);
    hxe_time t = hxe_board_run(b, HXE_S(1));
    HXCHECK(b->stopped);
    HXCHECK_EQ_UINT(t, HXE_MS(40));
    HXCHECK(strstr(out, "ab") != NULL);
    HXCHECK(strstr(traced, "0.020000000 scope 1") != NULL);
    HXCHECK(strstr(traced, "0.021000000 scope Z") != NULL);
    HXCHECK(b->chip->mcusr & HXE_M328P_EXTRF);
    hxe_board_free(b);
}

HXTEST(ramps_and_sines) {
    write_file("adc.hex", fw_adc_hex);
    char err[512] = "";
    hxe_board *b = load("[chip.u1]\nfirmware = adc.hex\n"
                        "[device.env]\ntype = bme280\naddr = 0x77\ntemperature = 20\n"
                        "[device.pot]\ntype = analog\npin = A0\nvolts = 1\n", err, sizeof err);
    if (!b) hxtests_note("%s", err);
    HXREQUIRE(b != NULL);
    HXREQUIRE_EQ_INT(hxe_board_stimulus(b,
        "100ms  env.temperature = ramp(30, 1s)\n"
        "100ms  pot.volts = sine(2.5, 1.0, 10Hz)\n", "inline", err, sizeof err), 0);
    hxe_board_dev *env = hxe_board_dev_get(b, "env"), *pot = hxe_board_dev_get(b, "pot");
    HXREQUIRE(env && pot);
    hxe_board_run(b, HXE_MS(50));                    /* adc.hex ends early; time still passes */
    hxe_sched_run(&b->sched, NULL, HXE_MS(600));
    HXCHECK(fabs(hxe_param_at(&env->p[0], HXE_MS(600)) - 25.0) < 1e-9);
    HXCHECK(fabs(hxe_param_at(&env->p[0], HXE_S(5)) - 30.0) < 1e-9);
    HXCHECK(fabs(hxe_param_at(&pot->p[0], HXE_MS(125)) - 3.5) < 1e-9);   /* a quarter period in */
    HXCHECK(fabs(hxe_avr_adc_volts(&b->chip->adc, 0, HXE_MS(125)) - 3.5) < 1e-9);
    hxe_board_free(b);
}

static void expect_error(const char *cfg, const char *stim, const char *want) {
    char err[512] = "";
    write_file("hello.hex", fw_hello_hex);
    hxe_board *b = load(cfg, err, sizeof err);
    if (b && stim) {
        if (!hxe_board_stimulus(b, stim, "s.stim", err, sizeof err)) err[0] = 0;
        hxe_board_free(b);
        b = NULL;
    } else if (b) {
        hxe_board_free(b);
        err[0] = 0;
    }
    if (!strstr(err, want)) hxtests_note("wanted \"%s\", got \"%s\"", want, err);
    HXCHECK(strstr(err, want) != NULL);
}

HXTEST(mistakes_are_reported_where_they_are) {
    const char *ok = "[chip.u1]\nfirmware = hello.hex\n";
    expect_error("[chip.u1]\nfirmware = hello.hex\nclok = 16MHz\n", NULL, "board.cfg:3: [chip.u1] has no use for clok");
    expect_error("[chip.u1]\nfirmware = hello.hex\n[device.x]\ntype = lamp\n", NULL, "board.cfg:4: no device type lamp");
    expect_error("[chip.u1]\nfirmware = hello.hex\n[device.x]\ntype = led\npin = PB9\n", NULL, "board.cfg:5: no pin PB9");
    expect_error("[chip.u1]\nfirmware = missing.hex\n", NULL, "board.cfg:2:");
    expect_error("[chip.u1]\nfirmware = hello.hex\n[chip.u2]\n", NULL, "a second chip");
    expect_error("[chip.u1\n", NULL, "board.cfg:1: a section header needs its ']'");
    expect_error(ok, "1s nobody.press\n", "s.stim:1: no device or chip called nobody");
    expect_error(ok, "\n\nsoon u1.reset\n", "s.stim:3: soon isn't a time");
    expect_error(ok, "1s u1.PB5 = 2\n", "s.stim:1: a pin is driven to 0, 1 or z");
    expect_error(ok, "1s u1.uart0 = hi\n", "s.stim:1: what to type goes in double quotes");
}

HXTEST(command_line_sections_win_over_the_file) {
    write_file("hello.hex", fw_hello_hex);
    write_file("board.cfg", "[chip.main]\nfirmware = nothere.hex\nclock = 8MHz\n");
    char err[512] = "";
    hxe_board *b = hxe_board_new();
    HXREQUIRE(b != NULL);
    char over[1200];
    snprintf(over, sizeof over, "[chip]\nfirmware = \"%s\"\nclock = 16MHz\n", path("hello.hex"));
    int rc = hxe_board_add_file(b, path("board.cfg"), err, sizeof err) ||
             hxe_board_add(b, over, "cmdline", ".", err, sizeof err) || hxe_board_build(b, err, sizeof err);
    if (rc) hxtests_note("%s", err);
    HXREQUIRE_EQ_INT(rc, 0);
    HXCHECK_EQ_STR(b->chip_name, "main");
    HXCHECK_EQ_UINT(b->chip->cpu.period, HXE_NS(62) + HXE_PS(500));
    out[0] = 0;
    b->console.out = to_out;
    hxe_board_run(b, HXE_S(1));
    HXCHECK_EQ_STR(out, "hello, hxemu\n9600\n");
    hxe_board_free(b);
}

/* freed mid-run, with events queued in devices (a measuring sensor, a buzzer's
 * next block, a bouncing button) and in the chip: nothing touches freed memory */
HXTEST(free_with_events_pending) {
    write_file("tone.hex", fw_tone_hex);
    write_file("hello.hex", fw_hello_hex);
    char err[512] = "";
    hxe_board *b = load("[chip.u1]\nfirmware = tone.hex\n"
                        "[device.bz]\ntype = buzzer\npin = D9\nwav = out.wav\n"
                        "[device.env]\ntype = bme280\n"
                        "[device.btn]\ntype = button\npin = D2\nbounce = 5ms\n", err, sizeof err);
    if (!b) hxtests_note("%s", err);
    HXREQUIRE(b != NULL);
    hxe_board_dev *env = hxe_board_dev_get(b, "env"), *btn = hxe_board_dev_get(b, "btn");
    HXREQUIRE(env && btn);
    hxe_board_run(b, HXE_MS(30));
    env->bme.regs[0xF5] = 0;
    hxe_i2c_start(&b->chip->twi.bus, 0x76, false, b->sched.now);         /* normal mode, by hand */
    hxe_i2c_write(&b->chip->twi.bus, 0xF4, b->sched.now);
    hxe_i2c_write(&b->chip->twi.bus, 0x27, b->sched.now);
    hxe_i2c_stop(&b->chip->twi.bus, b->sched.now);
    hxe_button_set(&btn->btn, true);
    hxe_board_run(b, HXE_MS(31));
    HXCHECK(hxe_event_pending(&env->bme.ev));
    HXCHECK(hxe_event_pending(&btn->btn.ev));
    HXCHECK(hxe_event_pending(&hxe_board_dev_get(b, "bz")->bz.ev));
    hxe_board_free(b);                                                   /* ASan watches */
}

HXTESTS_MAIN()
